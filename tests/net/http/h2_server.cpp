//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http/2: the module's server over HTTP/2 (detail/h2/serve.h), with the same
// handlers as HTTP/1.1, against Go's net/http client (tools/h2_oracle.go,
// built with go) and curl with nghttp2: over TLS when ALPN chose "h2", on a
// plain port by prior knowledge (h2c) beside HTTP/1.1; one request, a
// hundred at once on one connection, a body both ways, a response flushed
// in pieces, request::proto(), a hijack refused. Skipped without go or curl.
#include <tests/types.h>
#include <tests/net/loopback_target.h>
#include <tests/common/temp_dir.h>
#include <tests/common/eventually.h>
#include <src/net/http/detail/h2/serve.h>
#include <tests/common/memory_meter.h>
#include <tests/net/helper_process.h>
#include <tests/source_root.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/http.h>
#include <src/net/http/detail/h2/frame.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/wire_room.h>
#include <sgcl/async/timeout.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/detail/server_state_state.h>   // server_close_test_hook, server_link_test_hook

#include <atomic>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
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
            return test_helpers::go_helper("tools/h2_oracle.go", "sgcl_h2_oracle");
        }();
        return path;
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    std::vector<std::string> lines_with(const std::string& out, const std::string& prefix) {
        std::vector<std::string> v;
        std::istringstream in(out);
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind(prefix, 0) == 0) {
                v.push_back(line);
            }
        }
        return v;
    }

    std::string field(const std::string& line, const std::string& name) {
        auto at = line.find(name + "=");
        if (at == std::string::npos) {
            return "";
        }
        at += name.size() + 1;
        return line.substr(at, line.find(' ', at) - at);
    }

    // the requests of /slow its handler has begun
    std::atomic<int> slow_entered{0};

    net::http::server handlers() {
        net::http::server s;
        s.h2c = true;
        s.route("GET /hello", [](net::http::request r, net::http::response_writer w) {
            w.set_header("Content-Type", "text/plain");
            w.write("hello over " + r.proto() + "\n");
        });
        s.route("POST /echo", [](net::http::request r, net::http::response_writer w) -> async::task<> {
            auto body = co_await r.async_bytes();
            if (!body) {
                w.error(net::http::status::bad_request);
                co_return;
            }
            w.write(*body);
        });
        s.route("GET /stream", [](net::http::request, net::http::response_writer w) -> async::task<> {
            for (int i = 0; i < 3; ++i) {
                w.write(sgcl::string("part " + std::to_string(i) + "\n"));
                auto f = co_await w.async_flush();
                if (!f) {
                    co_return;
                }
            }
        });
        s.route("GET /big", [](net::http::request, net::http::response_writer w) {
            w.write(sgcl::string(std::string(300000, 'b')));
        });
        s.route("GET /slow", [](net::http::request, net::http::response_writer w) -> async::task<> {
            ++slow_entered;
            co_await async::after(300ms);
            w.write("slow\n");
        });
        s.route("POST /trailers", [](net::http::request r, net::http::response_writer w) -> async::task<> {
            auto body = co_await r.async_bytes();
            w.write(sgcl::string("body=" + std::to_string(body ? body->size() : 0) + " x-sum=" + std::string(r.trailers().get("x-sum").as_string_view()) + "\n"));
        });
        s.route("GET /hijack", [](net::http::request, net::http::response_writer w) {
            auto h = w.hijack();
            w.write(h ? "hijacked\n" : "no hijack\n");
        });
        return s;
    }

    struct Running {
        net::http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        uint16_t port = 0;

        Running(net::http::server s, bool secure)
        : server(s) {
            if (secure) {
                net::tls::config c;
                c.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
                c.alpn = {sgcl::string("h2"), sgcl::string("http/1.1")};
                auto l = net::tls::listen("127.0.0.1:0", c);
                EXPECT_TRUE(l.has_value());
                listener = *l;
            } else {
                listener = *net::tcp::listen("127.0.0.1:0");
            }
            port = listener.local_endpoint().port();
            serving = async::spawn(server.async_serve(listener));
        }

        ~Running() {
            server.close();
            (void)serving.wait();
        }

        std::string go(const std::string& args, bool secure) const {
            std::string cmd = "'" + oracle() + "' -connect 127.0.0.1:" + std::to_string(port) + " ";
            cmd += secure ? "-ca '" + testdata("ca.pem") + "' -servername localhost " : "-protocols h2c ";
            return run(cmd + args + " 2>&1");
        }
    };
}

// Go's client, h2 by prior knowledge on a plain port: the handler's proto
// is HTTP/2.0, as the response's
TEST(H2Server_Tests, GoClientH2c) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    Running r(handlers(), false);
    auto out = r.go("-path /hello -print", false);
    auto resp = lines_with(out, "RESP 0 ");
    ASSERT_EQ(resp.size(), 1u) << out;
    EXPECT_NE(resp[0].find(" 200 HTTP/2.0 "), std::string::npos) << out;
    EXPECT_NE(out.find("BODY 0 hello over HTTP/2.0"), std::string::npos) << out;
}

// Over TLS, h2 chosen by ALPN
TEST(H2Server_Tests, GoClientTlsAlpn) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    Running r(handlers(), true);
    auto out = r.go("-path /hello -print", true);
    auto resp = lines_with(out, "RESP 0 ");
    ASSERT_EQ(resp.size(), 1u) << out;
    EXPECT_NE(resp[0].find(" 200 HTTP/2.0 h2 "), std::string::npos) << out;
    EXPECT_NE(out.find("BODY 0 hello over HTTP/2.0"), std::string::npos) << out;
}

// A hundred requests at once: one connection, streams side by side (up
// to our MAX_CONCURRENT_STREAMS, 250)
TEST(H2Server_Tests, HundredStreamsOneConnection) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    for (bool secure : {false, true}) {
        SCOPED_TRACE(secure ? "tls" : "h2c");
        Running r(handlers(), secure);
        auto out = r.go("-path /big -n 100", secure);
        auto resp = lines_with(out, "RESP ");
        ASSERT_EQ(resp.size(), 100u) << out;
        for (auto& l : resp) {
            EXPECT_EQ(field(l, "bytes"), "300000") << l;
        }
        EXPECT_NE(out.find("CONNS 1"), std::string::npos) << out;
    }
}

// A body both ways, larger than the windows (65535 at the start)
TEST(H2Server_Tests, BodyBothWays) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    for (bool secure : {false, true}) {
        SCOPED_TRACE(secure ? "tls" : "h2c");
        Running r(handlers(), secure);
        auto out = r.go("-method POST -path /echo -body 1000000 -n 4", secure);
        auto sent = lines_with(out, "SENT ");
        auto resp = lines_with(out, "RESP ");
        ASSERT_EQ(sent.size(), 1u) << out;
        ASSERT_EQ(resp.size(), 4u) << out;
        for (auto& l : resp) {
            EXPECT_EQ(field(l, "bytes"), "1000000") << l;
            EXPECT_EQ(field(l, "crc32"), field(sent[0], "crc32")) << l;
        }
    }
}

// A flush is DATA without END_STREAM: the pieces come as written
TEST(H2Server_Tests, FlushedPieces) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    Running r(handlers(), false);
    auto out = r.go("-path /stream -print", false);
    EXPECT_NE(out.find("BODY 0 part 0\nBODY 0 part 1\nBODY 0 part 2"), std::string::npos) << out;
}

// Hijack refused on a stream: the handler answers without it
TEST(H2Server_Tests, HijackRefused) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    Running r(handlers(), false);
    auto out = r.go("-path /hijack -print", false);
    EXPECT_NE(out.find("BODY 0 no hijack"), std::string::npos) << out;
}

// HTTP/1.1 still on the h2c port; our own client (HTTP/1.1) sees proto 1.1
TEST(H2Server_Tests, Http11BesideH2c) {
    Running r(handlers(), false);
    net::http::client c;
    auto res = c.get(sgcl::string("http://127.0.0.1:" + std::to_string(r.port) + "/hello"));
    ASSERT_TRUE(res) << std::string(res.error().message().as_string_view());
    EXPECT_EQ(res->proto(), "HTTP/1.1");
    EXPECT_EQ(*res->text(), "hello over HTTP/1.1\n");
}

// curl with nghttp2: --http2-prior-knowledge on the plain port, --http2
// over TLS
TEST(H2Server_Tests, Curl) {
    if (!test_helpers::have_tool("curl") || run("curl -V").find("HTTP2") == std::string::npos) {
        GTEST_SKIP() << "no curl with HTTP/2 on the PATH";
    }
    {
        Running r(handlers(), false);
        auto out = run("curl -s --max-time 30 --http2-prior-knowledge -w '%{http_version}' http://127.0.0.1:" + std::to_string(r.port) + "/hello 2>&1");
        EXPECT_EQ(out, "hello over HTTP/2.0\n2");
        std::string post = "curl -s --max-time 30 --http2-prior-knowledge --data-binary 'posted by curl' http://127.0.0.1:" + std::to_string(r.port) + "/echo 2>&1";
        EXPECT_EQ(run(post), "posted by curl");
    }
    {
        Running r(handlers(), true);
        auto out = run("curl -s --max-time 30 --http2 --cacert '" + testdata("ca.pem") + "' -w '%{http_version}'" + sgcl_test::curl_by_name("https", "localhost", r.port, "/hello") + "2>&1");
        EXPECT_EQ(out, "hello over HTTP/2.0\n2");
    }
}

// The request's trailers (HEADERS after DATA, END_STREAM with them)
TEST(H2Server_Tests, RequestTrailers) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    Running r(handlers(), false);
    auto out = r.go("-method POST -path /trailers -body 70000 -trailer x-sum=abc -print", false);
    EXPECT_NE(out.find("BODY 0 body=70000 x-sum=abc"), std::string::npos) << out;
}

// shutdown() on a connection with streams open: they finish, the client
// gets every answer, the connection ends with GOAWAY and shutdown returns
TEST(H2Server_Tests, ShutdownGraceful) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    Running r(handlers(), false);
    std::string out;
    slow_entered = 0;
    std::thread client([&] {
        out = r.go("-path /slow -n 5", false);
    });
    // the five streams open (their handlers begun), waited for (30 s a net),
    // not a sleep of 150 ms: a loaded machine started Go's client later and
    // the shutdown came before it connected (RULES, tests under load)
    for (auto start = std::chrono::steady_clock::now(); slow_entered.load() < 5 && std::chrono::steady_clock::now() - start < 30s;) {
        std::this_thread::sleep_for(1ms);
    }
    auto began = std::chrono::steady_clock::now();
    r.server.shutdown();
    auto took = std::chrono::steady_clock::now() - began;
    client.join();
    EXPECT_EQ(lines_with(out, "RESP ").size(), 5u) << out;
    EXPECT_TRUE(lines_with(out, "ERROR").empty()) << out;
    EXPECT_LT(took, 30s);   // a net for a shutdown that never returns (RULES, tests under load), not a measure
}

// serve_tls completes the config's ALPN as Go's ListenAndServeTLS does
// (adjustNextProtos): h2 added at the end when on and absent, http/1.1
// added when absent, the order given kept (the server's order is the
// preference)
TEST(H2Server_Tests, ServeTlsAlpnList) {
    auto alpn = [](std::vector<std::string> given, bool http2) {
        net::tls::config c;
        for (auto& p : given) {
            c.alpn.push_back(sgcl::string(p));
        }
        std::string out;
        for (auto& p : net::http::detail::adjusted_alpn(c, http2).alpn) {
            out += std::string(p.as_string_view()) + ",";
        }
        return out;
    };
    EXPECT_EQ(alpn({}, true), "h2,http/1.1,");
    EXPECT_EQ(alpn({"http/1.1"}, true), "http/1.1,h2,");
    EXPECT_EQ(alpn({"h2"}, true), "h2,http/1.1,");
    EXPECT_EQ(alpn({"acme-tls/1"}, true), "acme-tls/1,h2,http/1.1,");
    EXPECT_EQ(alpn({"h2", "http/1.1"}, false), "http/1.1,");
    EXPECT_EQ(alpn({}, false), "http/1.1,");
}

// Go's client (offering h2 and http/1.1) against serve_tls: a config
// without ALPN gives h2; {"http/1.1"} stays HTTP/1.1, being first in the
// server's order
TEST(H2Server_Tests, ServeTlsGoClient) {
    if (oracle().empty()) {
        GTEST_SKIP() << "no go to build tools/h2_oracle.go with";
    }
    for (bool only11 : {false, true}) {
        SCOPED_TRACE(only11 ? "alpn {http/1.1}" : "alpn {}");
        net::tls::config c;
        c.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        if (only11) {
            c.alpn = {sgcl::string("http/1.1")};
        }
        uint16_t port = 0;
        {
            auto probe = net::tcp::listen("127.0.0.1:0");   // a free port, handed to serve_tls
            ASSERT_TRUE(probe.has_value());
            port = probe->local_endpoint().port();
            (void)probe->close();
        }
        net::http::server s = handlers();
        auto serving = async::spawn(s.async_serve_tls(sgcl::string("127.0.0.1:" + std::to_string(port)), c));
        std::string out;
        // until it listens: 30 s a net (RULES, tests under load), not a measure
        for (const auto until = std::chrono::steady_clock::now() + 30s; std::chrono::steady_clock::now() < until;) {
            out = run("'" + oracle() + "' -connect 127.0.0.1:" + std::to_string(port) + " -ca '" + testdata("ca.pem") + "' -servername localhost -path /hello 2>&1");
            if (!lines_with(out, "RESP 0 ").empty()) {
                break;
            }
            std::this_thread::sleep_for(100ms);
        }
        s.close();
        (void)serving.wait();
        auto resp = lines_with(out, "RESP 0 ");
        ASSERT_EQ(resp.size(), 1u) << out;
        if (only11) {
            EXPECT_NE(resp[0].find(" 200 HTTP/1.1 http/1.1 "), std::string::npos) << out;
        } else {
            EXPECT_NE(resp[0].find(" 200 HTTP/2.0 h2 "), std::string::npos) << out;
        }
    }
}

namespace {
    namespace h2 = sgcl::net::http::detail::h2;

    // A client of HTTP/2 by hand over a plain connection (h2c): frames
    // written with FrameWriter and HPACK's Encoder, the server's frames
    // read back one at a time, each read bounded by a deadline
    struct RawClient {
    public:
        using families = sgcl::families<io::family::reader, io::family::writer>;

        net::connection c;
        h2::Encoder enc;
        std::string in;

        explicit RawClient(uint16_t port) {
            c = *net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(port)));
            std::string out(h2::Preface, h2::PrefaceSize);
            h2::FrameWriter(out).settings(nullptr, 0);
            send(out);
        }

        // Over a connection made already (TLS with ALPN h2), its requests'
        // :scheme https; the preface is the caller's to send
        explicit RawClient(net::connection over)
        : c(std::move(over))
        , scheme("https") {
        }

        std::string scheme = "http";

        void send(const std::string& bytes) {
            ASSERT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        }

        void request(uint32_t id, const std::string& method, const std::string& path, bool end_stream, const std::string& length = "",
                     bool expect_continue = false) {
            send(request_frame(id, method, path, end_stream, length, expect_continue));
        }

        // A request's HEADERS frame, not sent
        std::string request_frame(uint32_t id, const std::string& method, const std::string& path, bool end_stream, const std::string& length = "",
                                  bool expect_continue = false) {
            std::string b;
            enc.encode(b, ":method", method);
            enc.encode(b, ":scheme", scheme);
            enc.encode(b, ":authority", "localhost");
            enc.encode(b, ":path", path);
            if (!length.empty()) {
                enc.encode(b, "content-length", length);
            }
            if (expect_continue) {
                enc.encode(b, "expect", "100-continue");
            }
            std::string out;
            h2::FrameWriter(out).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), end_stream, true);
            return out;
        }

        void data(uint32_t id, size_t n, bool end_stream) {
            std::string body(n, 'd');
            std::string out;
            h2::FrameWriter(out).data(id, reinterpret_cast<const uint8_t*>(body.data()), body.size(), end_stream);
            send(out);
        }

        // The next frame of the server's matching `want`, within the
        // deadline; nullopt past it or at the connection's end. A wait for
        // a frame that comes is given 30 s, a net (RULES, tests under
        // load), not a measure; a short `within` is a window in which
        // nothing may come
        struct Got {
            h2::FrameType type;
            uint32_t stream;
            uint32_t code;
            std::string payload;
            uint32_t increment = 0;   // WINDOW_UPDATE's
            bool end = false;         // END_STREAM (DATA, HEADERS)
        };

        optional<Got> next(std::function<bool(const Got&)> want, std::chrono::milliseconds within) {
            auto until = sgcl::clock::now() + within;
            for (;;) {
                while (in.size() >= h2::FrameHeaderSize) {
                    auto f = h2::parse_frame(reinterpret_cast<const uint8_t*>(in.data()), in.size(), h2::LargestMaxFrameSize);
                    if (!f.has_value() || f->size == 0) {
                        break;
                    }
                    Got g{f->frame.type(), f->frame.header.stream, f->frame.error_code,
                          std::string(reinterpret_cast<const char*>(f->frame.payload.data()), f->frame.payload.size()), f->frame.increment,
                          f->frame.end_stream()};
                    in.erase(0, f->size);
                    if (want(g)) {
                        return g;
                    }
                }
                if (sgcl::clock::now() >= until) {
                    return nullopt;
                }
                c.set_read_deadline(until);
                char buf[16384];
                auto r = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
                if (!r || *r == 0) {
                    return nullopt;
                }
                in.append(buf, *r);
            }
        }
    };

    net::http::server timed() {
        net::http::server s;
        s.h2c = true;
        s.route("GET /hello", [](net::http::request r, net::http::response_writer w) {
            w.write("hello over " + r.proto() + "\n");
        });
        // reads nothing of the body for longer than the read_timeout
        s.route("POST /nobody", [](net::http::request, net::http::response_writer w) -> async::task<> {
            co_await async::after(1500ms);
            w.write("late\n");
        });
        // answers before its body, reading none
        s.route("POST /early", [](net::http::request, net::http::response_writer w) {
            w.write("early\n");
        });
        // the body read whole (read_everything, its content-length known)
        s.route("POST /whole", [](net::http::request r, net::http::response_writer w) -> async::task<> {
            auto body = co_await r.async_bytes();
            w.write(sgcl::string("got " + std::to_string(body ? body->size() : 0) + "\n"));
        });
        // answers later than the write_timeout
        s.route("GET /late", [](net::http::request, net::http::response_writer w) -> async::task<> {
            co_await async::after(1500ms);
            w.write("late\n");
        });
        return s;
    }

    // A handler held until the test lets it go (60 s at most): the path a
    // timeout of the server's must win against stays shut however late a
    // loaded machine runs that timeout, where a handler's own sleep of
    // 1.5 s could end first (RULES, tests under load)
    async::task<> held_by(const std::atomic<bool>& release) {
        for (const auto until = sgcl::clock::now() + 60s; !release.load() && sgcl::clock::now() < until;) {
            co_await async::after(5ms);
        }
    }

    // Lets a held handler go when the test's scope ends, an assertion's
    // early return included (pitfall 19); declared after the server, so
    // that it lets go before the server is closed
    struct Release {
        std::atomic<bool>& gate;
        ~Release() {
            gate = true;
        }
    };
}

// read_timeout per stream: a request whose body has not come whole by then
// (its handler reads none, the window stays shut) is reset CANCEL; the
// connection lives and serves the next stream
TEST(H2Server_Tests, StreamReadTimeout) {
    auto s = timed();
    s.read_timeout = 300ms;
    // /nobody's handler, held until the test lets it go (not a sleep of
    // 1.5 s a late timeout could outlast), telling when it ended
    static std::atomic<bool> handler_ended, release;
    handler_ended = false;
    release = false;
    s.route("POST /nobody-told", [](net::http::request, net::http::response_writer w) -> async::task<> {
        co_await held_by(release);
        handler_ended = true;
        w.write("late\n");
    });
    Running r(s, false);
    Release let_go{release};
    RawClient c(r.port);
    auto began = std::chrono::steady_clock::now();   // before the stream's timeout is armed
    c.request(1, "POST", "/nobody-told", false);
    c.data(1, 1000, false);
    auto rst = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(rst.has_value());
    EXPECT_EQ(rst->code, uint32_t(h2::ErrorCode::cancel));
    // before the handler's end, seen directly, not against the clock: the
    // handler is held until the test lets it go, so a reset that came with
    // its end, not with read_timeout, fails here (RULES, tests under load)
    EXPECT_FALSE(handler_ended.load());
    EXPECT_GE(std::chrono::steady_clock::now() - began, 250ms);   // not before read_timeout (300 ms)
    c.request(3, "GET", "/hello", true);
    auto body = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 3; }, 30000ms);
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ(body->payload, "hello over HTTP/2.0\n");
}

// write_timeout per stream: a response not whole by then is reset
// INTERNAL_ERROR (Go's onWriteTimeout); the connection lives
TEST(H2Server_Tests, StreamWriteTimeout) {
    auto s = timed();
    s.write_timeout = 300ms;
    Running r(s, false);
    RawClient c(r.port);
    c.request(1, "GET", "/late", true);
    auto rst = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(rst.has_value());
    EXPECT_EQ(rst->code, uint32_t(h2::ErrorCode::internal_error));
    c.request(3, "GET", "/hello", true);
    auto body = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 3; }, 30000ms);
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ(body->payload, "hello over HTTP/2.0\n");
}

// read_timeout of duration::max() (DESIGN 1091) is a limit never reached: the
// stream's point is its head's time plus the timeout saturated at the end of
// int64_t. Before, now + duration::max() overflowed into the past and the
// first tick reset the stream CANCEL, the handler's read failing. On the
// module's clock, a manual one: the body's first piece read, the clock moved
// two seconds twice (the ticker, once a second with this timeout, runs at
// each move, which returns when the woken tasks wait again), then the rest;
// the handler reads the body whole and answers
TEST(H2Server_Tests, StreamReadTimeoutOfMaxIsNone) {
    async::manual_clock clock;
    clock.install();
    tracked_ptr failure = make_tracked<std::atomic<int>>(0);   // 1: timed_out, 2: another error
    tracked_ptr read = make_tracked<std::atomic<size_t>>(0);
    auto s = timed();
    s.read_timeout = duration::max();
    s.route("POST /pieces", [failure, read](net::http::request r, net::http::response_writer w) -> async::task<> {
        auto body = r.body();
        sgcl::vector<byte> b(4096);   // an async read keeps its buffer: a managed one
        for (;;) {
            auto n = co_await body.async_read(b.as_slice());
            if (!n) {
                failure->store(n.error().code() == std::errc::timed_out ? 1 : 2);
                co_return;
            }
            if (*n == 0) {
                break;
            }
            read->fetch_add(*n);
        }
        w.write(sgcl::string("got " + std::to_string(read->load()) + "\n"));
    });
    Running r(std::move(s), false);
    RawClient c(r.port);
    c.request(1, "POST", "/pieces", false);   // no content-length: the handler starts at once
    c.data(1, 1000, false);
    ASSERT_TRUE(test_wait::eventually([&] { return read->load() == 1000 || failure->load() != 0; }));
    clock.advance(2s);
    clock.advance(2s);
    EXPECT_EQ(failure->load(), 0) << "the stream was reset by a tick";
    c.data(1, 1000, true);
    clock.uninstall();   // the answer read with the real clock's net
    auto got = c.next([](auto& g) { return (g.type == h2::FrameType::data || g.type == h2::FrameType::rst_stream) && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(int(got->type), int(h2::FrameType::data)) << "reset with code " << got->code;
    EXPECT_EQ(got->payload, "got 2000\n");
    EXPECT_EQ(failure->load(), 0);
}

// write_timeout of duration::max() (DESIGN 1091) the same: a response held
// across two moves of the manual clock (two ticks) is sent whole once its
// handler is let go. Before, the first tick reset it INTERNAL_ERROR
TEST(H2Server_Tests, StreamWriteTimeoutOfMaxIsNone) {
    async::manual_clock clock;
    clock.install();
    static std::atomic<bool> started, release;
    started = false;
    release = false;
    auto s = timed();
    s.write_timeout = duration::max();
    s.route("GET /held", [](net::http::request, net::http::response_writer w) -> async::task<> {
        started = true;
        co_await held_by(release);   // its 5 ms waits on the manual clock: each move wakes it
        w.write("held\n");
    });
    Running r(std::move(s), false);
    Release let_go{release};
    RawClient c(r.port);
    c.request(1, "GET", "/held", true);
    ASSERT_TRUE(test_wait::eventually([&] { return started.load(); }));
    clock.advance(2s);
    clock.advance(2s);
    release = true;
    clock.advance(10ms);   // the handler's wait ends: it answers
    clock.uninstall();     // the answer read with the real clock's net
    auto got = c.next([](auto& g) { return (g.type == h2::FrameType::data || g.type == h2::FrameType::rst_stream) && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(int(got->type), int(h2::FrameType::data)) << "reset with code " << got->code;
    EXPECT_EQ(got->payload, "held\n");
}

// body_idle_timeout over HTTP/2 (DESIGN 540, decision 29), as over HTTP/1.1:
// a handler that has waited in a read of its body for body_idle_timeout with
// nothing come has its stream reset CANCEL and its read fails timed_out (before:
// no bound by default, read_timeout being zero: a declared length and no DATA
// held the handler and its buffer for ever); the time is each read's, so a
// body that keeps coming goes on past it in all; zero is none
TEST(H2Server_Tests, StreamBodyIdleTimeout) {
    tracked_ptr failure = make_tracked<std::atomic<int>>(0);   // 1: timed_out, 2: another error
    auto with = [failure](duration idle) {
        auto s = timed();
        s.body_idle_timeout = idle;
        s.route("POST /idle", [failure](net::http::request r, net::http::response_writer w) -> async::task<> {
            auto body = co_await r.async_bytes();
            if (!body) {
                failure->store(body.error().code() == std::errc::timed_out ? 1 : 2);
                co_return;
            }
            w.write(sgcl::string("got " + std::to_string(body->size()) + "\n"));
        });
        return s;
    };
    {
        Running r(with(500ms), false);
        RawClient c(r.port);
        auto began = std::chrono::steady_clock::now();   // before the read's wait is armed
        c.request(1, "POST", "/idle", false, "5000");
        c.data(1, 1000, false);
        auto rst = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 1; }, 30000ms);
        ASSERT_TRUE(rst.has_value());
        EXPECT_EQ(rst->code, uint32_t(h2::ErrorCode::cancel));
        EXPECT_GE(std::chrono::steady_clock::now() - began, 400ms);   // not before body_idle_timeout (500 ms)
        EXPECT_TRUE(test_wait::eventually([&] { return failure->load() != 0; }));
        EXPECT_EQ(failure->load(), 1);
    }
    {
        // each read anew. The idle time on the module's clock, a manual one:
        // each piece is sent and the handler's read of it waited for (the
        // bytes it counts), then the clock moves 300 ms, short of a timeout
        // of 500 ms; ten pieces are 3 s of the clock in all. Correct code
        // arms the timeout anew for each read and never resets the stream;
        // a time counted from the first read resets it at the second piece.
        // Nothing waits for the real clock (1000 bytes every 150 ms against
        // 500 ms, then every 50 ms against 2 s before)
        failure->store(0);
        async::manual_clock clock;
        clock.install();
        tracked_ptr read = make_tracked<std::atomic<size_t>>(0);
        auto s = timed();
        s.body_idle_timeout = 500ms;
        s.route("POST /pieces", [failure, read](net::http::request r, net::http::response_writer w) -> async::task<> {
            auto body = r.body();
            sgcl::vector<byte> b(4096);   // an async read keeps its buffer: a managed one
            for (;;) {
                auto n = co_await body.async_read(b.as_slice());
                if (!n) {
                    failure->store(n.error().code() == std::errc::timed_out ? 1 : 2);
                    co_return;
                }
                if (*n == 0) {
                    break;
                }
                read->fetch_add(*n);
            }
            w.write(sgcl::string("got " + std::to_string(read->load()) + "\n"));
        });
        Running r(std::move(s), false);
        RawClient c(r.port);
        c.request(1, "POST", "/pieces", false);   // no content-length: the handler starts at once
        size_t sent = 0;
        for (int i = 0; i < 10; ++i) {
            c.data(1, 1000, false);
            sent += 1000;
            ASSERT_TRUE(test_wait::eventually([&] { return read->load() == sent || failure->load() != 0; })) << "piece " << i;
            ASSERT_EQ(failure->load(), 0) << "piece " << i;
            clock.advance(300ms);
        }
        c.data(1, 1000, true);
        sent += 1000;
        clock.uninstall();   // the answer read with the real clock's net
        auto body = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 1; }, 30000ms);
        ASSERT_TRUE(body.has_value());
        EXPECT_EQ(body->payload, "got " + std::to_string(sent) + "\n");
        EXPECT_EQ(failure->load(), 0);
    }
    {
        failure->store(0);
        Running r(with(duration::zero()), false);   // none
        RawClient c(r.port);
        c.request(1, "POST", "/idle", false, "2000");
        c.data(1, 1000, false);
        auto rst = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 1; }, 1000ms);
        EXPECT_FALSE(rst.has_value());
        c.data(1, 1000, true);
        auto body = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 1; }, 30000ms);
        ASSERT_TRUE(body.has_value());
        EXPECT_EQ(body->payload, "got 2000\n");
        EXPECT_EQ(failure->load(), 0);
    }
}

// A body with its content-length read whole: straight into a vector of its
// size, and known ended with its last byte, so the response ends the
// stream with no RST_STREAM after it (a body left unread would get
// NO_ERROR, §8.1)
TEST(H2Server_Tests, BodyWithLengthReadWhole) {
    Running r(timed(), false);
    RawClient c(r.port);
    c.request(1, "POST", "/whole", false, "5000");
    c.data(1, 3000, false);
    c.data(1, 2000, true);
    auto body = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(body.has_value());
    EXPECT_EQ(body->payload, "got 5000\n");
    c.request(3, "GET", "/hello", true);
    bool reset = false;
    auto next = c.next([&](auto& g) {
        reset = reset || (g.type == h2::FrameType::rst_stream && g.stream == 1);
        return g.type == h2::FrameType::data && g.stream == 3;
    }, 30000ms);
    ASSERT_TRUE(next.has_value());
    EXPECT_FALSE(reset);
}

// A malformed request's body (DATA past its content-length) or trailers
// with a pseudo-field: the stream's PROTOCOL_ERROR (§8.1.1, §8.1)
TEST(H2Server_Tests, MalformedBodyAndTrailers) {
    Running r(timed(), false);
    RawClient c(r.port);
    c.request(1, "POST", "/whole", false, "10");
    c.data(1, 11, true);
    auto rst = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(rst.has_value());
    EXPECT_EQ(rst->code, uint32_t(h2::ErrorCode::protocol_error));
    c.request(3, "POST", "/whole", false);
    c.data(3, 4, false);
    std::string t;
    c.enc.encode(t, ":path", "/x");
    std::string out;
    h2::FrameWriter(out).headers(3, reinterpret_cast<const uint8_t*>(t.data()), t.size(), true, true);
    c.send(out);
    auto rst3 = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 3; }, 30000ms);
    ASSERT_TRUE(rst3.has_value());
    EXPECT_EQ(rst3->code, uint32_t(h2::ErrorCode::protocol_error));
}

// Response bodies on both sides of the in-place 64 bytes and of a block
// (ByteChunk::Room, 8176): the same bytes over HTTP/1.1 (our client) and
// HTTP/2 (Go's client, CRC32 of what it got)
TEST(H2Server_Tests, BodySizesAcrossBlocks) {
    Running r(handlers(), false);
    net::http::client c;
    for (size_t n : {size_t(0), size_t(1), size_t(64), size_t(65), size_t(8176), size_t(8177), size_t(16352), size_t(70000)}) {
        SCOPED_TRACE(n);
        std::string body(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            body[i] = char(i % 251);
        }
        auto res = c.post(sgcl::string("http://127.0.0.1:" + std::to_string(r.port) + "/echo"), "application/octet-stream", sgcl::string(body));
        ASSERT_TRUE(res) << std::string(res.error().message().as_string_view());
        EXPECT_EQ(res->proto(), "HTTP/1.1");
        EXPECT_EQ(std::string(res->text()->as_string_view()), body);
        if (!oracle().empty()) {
            auto out = r.go("-method POST -path /echo -body " + std::to_string(n), false);
            auto sent = lines_with(out, "SENT ");
            auto resp = lines_with(out, "RESP 0 ");
            ASSERT_EQ(resp.size(), 1u) << out;
            EXPECT_EQ(field(resp[0], "bytes"), std::to_string(n)) << out;
            if (!sent.empty()) {
                EXPECT_EQ(field(resp[0], "crc32"), field(sent[0], "crc32")) << out;
            }
        }
    }
}

// shutdown() with an HTTP/2 connection kept idle by a client (its streams
// all done, the client holding the connection for the next request):
// closed as an idle connection of HTTP/1.1 is, shutdown returns at once
TEST(H2Server_Tests, ShutdownClosesAnIdleH2Connection) {
    for (int round = 0; round < 3; ++round) {
        net::http::server s = handlers();
        net::listener l = *net::tcp::listen("127.0.0.1:0");
        auto serving = async::spawn(s.async_serve(l));
        net::http::client c;
        c.h2c = true;
        auto res = c.get(sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/hello"));
        ASSERT_TRUE(res) << std::string(res.error().message().as_string_view());
        EXPECT_EQ(res->proto(), "HTTP/2.0");
        EXPECT_EQ(*res->text(), "hello over HTTP/2.0\n");
        std::this_thread::sleep_for(50ms);   // the handler released: the connection idle
        // shutdown's end within 30 s, a net (RULES, tests under load),
        // not a measure: a shutdown that waited on the idle connection would
        // wait for its idle_timeout (120 s by default) or the client's close,
        // past the net (the bound was 2 s)
        auto done = async::with_timeout(s.async_shutdown(), 30s).wait();
        EXPECT_TRUE(done) << "shutdown waited on an idle HTTP/2 connection";
        s.close();
        (void)serving.wait();
    }
}

// The connection's window given back for bodies taken (consumed, and for a
// stream that has ended consumed_ended, gathered without the connection's
// lock): 600 requests of 1000 bytes one after another, each read whole by
// its handler; past half the connection's window (1 MB announced) one
// WINDOW_UPDATE on stream 0 with what was taken by then, 524 288 bytes and
// at most one body more; nothing on the streams (each had ended)
TEST(H2Server_Tests, ConnectionWindowGivenBack) {
    Running r(timed(), false);
    RawClient c(r.port);
    std::vector<uint32_t> updates;
    size_t stream_updates = 0;
    for (uint32_t i = 0; i < 600; ++i) {
        const uint32_t id = 1 + 2 * i;
        c.request(id, "POST", "/whole", false, "1000");
        c.data(id, 1000, true);
        auto body = c.next([&](auto& g) {
            if (g.type == h2::FrameType::window_update) {
                if (g.stream == 0) {
                    updates.push_back(g.increment);
                } else {
                    ++stream_updates;
                }
            }
            return g.type == h2::FrameType::data && g.stream == id;
        }, 30000ms);
        ASSERT_TRUE(body.has_value()) << i;
        ASSERT_EQ(body->payload, "got 1000\n");
    }
    ASSERT_EQ(updates.size(), 2u);   // the preface's, then one past half the window
    EXPECT_EQ(updates[0], (1u << 20) - 65535u);
    EXPECT_GE(updates[1], 524288u);
    EXPECT_LT(updates[1], 524288u + 1000u);
    EXPECT_EQ(stream_updates, 0u);
}

// The order of the frames when handlers write their responses themselves
// and the pump writes the rest: 200 requests at once on one connection,
// their responses read back in the order they came, every field block
// decoded by one HPACK decoder (a block out of the encoder's order would
// fail it), every stream's HEADERS before its DATA, each stream ended once
TEST(H2Server_Tests, FramesInOrderAcrossStreams) {
    Running r(timed(), false);
    RawClient c(r.port);
    constexpr uint32_t N = 200;
    for (uint32_t i = 0; i < N; ++i) {
        const uint32_t id = 1 + 2 * i;
        if (i % 2) {
            c.request(id, "GET", "/hello", true);
        } else {
            c.request(id, "POST", "/whole", false, "3000");
            c.data(id, 3000, true);
        }
    }
    h2::Decoder decoder;
    std::vector<int> headed(2 * N + 2, 0), ended(2 * N + 2, 0);
    uint32_t done = 0;
    bool broken = false;
    std::string blocks;
    while (done < N && !broken) {
        auto f = c.next([](auto& g) { return g.type == h2::FrameType::headers || g.type == h2::FrameType::data || g.type == h2::FrameType::continuation; }, 30000ms);
        if (!f) {
            break;
        }
        ASSERT_LT(f->stream, 2 * N + 2);
        if (f->type == h2::FrameType::headers) {
            auto block = decoder.decode(span<const byte>(reinterpret_cast<const byte*>(f->payload.data()), f->payload.size()), 1 << 20);
            ASSERT_TRUE(block.has_value()) << "stream " << f->stream;
            EXPECT_EQ(std::string(block->fields.get(":status").as_string_view()), "200");
            ++headed[f->stream];
        } else if (f->type == h2::FrameType::data) {
            if (!headed[f->stream]) {
                broken = true;   // DATA before its HEADERS
            }
            if (f->payload.size() == 0 || f->payload.back() == '\n') {
                ++ended[f->stream];
                ++done;
            }
        }
    }
    EXPECT_FALSE(broken);
    EXPECT_EQ(done, N);
    for (uint32_t i = 0; i < N; ++i) {
        EXPECT_EQ(headed[1 + 2 * i], 1) << i;
        EXPECT_EQ(ended[1 + 2 * i], 1) << i;
    }
}

// When a handler starts (SmallBody): a request with a small declared body
// has its handler started with the body's first bytes, not its HEADERS; one
// with END_STREAM on its HEADERS, or asking Expect: 100-continue, or with a
// body past 16 KB, at once with its HEADERS
TEST(H2Server_Tests, HandlerStartsWithTheBodyOfASmallRequest) {
    Running r(timed(), false);
    RawClient c(r.port);
    auto response = [&](uint32_t id, std::chrono::milliseconds within) {
        return c.next([id](auto& g) { return g.type == h2::FrameType::data && g.stream == id; }, within);
    };
    // END_STREAM on the HEADERS: at once
    c.request(1, "POST", "/early", true, "0");
    auto r1 = response(1, 30000ms);
    ASSERT_TRUE(r1.has_value());
    EXPECT_EQ(r1->payload, "early\n");
    // a small body, none of it yet: the handler waits for it
    c.request(3, "POST", "/early", false, "10");
    EXPECT_FALSE(response(3, 300ms).has_value());
    c.data(3, 10, true);
    auto r3 = response(3, 30000ms);
    ASSERT_TRUE(r3.has_value());
    EXPECT_EQ(r3->payload, "early\n");
    // Expect: 100-continue: at once with the HEADERS, before any body
    c.request(5, "POST", "/early", false, "10", true);
    auto r5 = response(5, 30000ms);
    ASSERT_TRUE(r5.has_value());
    EXPECT_EQ(r5->payload, "early\n");
    // a body past 16 KB: at once with the HEADERS
    c.request(7, "POST", "/early", false, "20000");
    auto r7 = response(7, 30000ms);
    ASSERT_TRUE(r7.has_value());
    // no content-length: at once
    c.request(9, "POST", "/early", false);
    auto r9 = response(9, 30000ms);
    ASSERT_TRUE(r9.has_value());
    // a deferred request reset by the client before its body: its place
    // comes back (the next request is served)
    c.request(11, "POST", "/early", false, "10");
    std::string rst;
    h2::FrameWriter(rst).rst_stream(11, h2::ErrorCode::cancel);
    c.send(rst);
    c.request(13, "GET", "/hello", true);
    auto r13 = response(13, 30000ms);
    ASSERT_TRUE(r13.has_value());
    EXPECT_EQ(r13->payload, "hello over HTTP/2.0\n");
}

// Deferred handlers do not keep places: max_concurrent_streams requests
// with small bodies, reset one by one before their bodies, then as many
// served; the server's handlers never wait on the ones that never started
TEST(H2Server_Tests, DeferredHandlersGiveTheirPlacesBack) {
    auto s = timed();
    s.max_concurrent_streams = 4;
    Running r(s, false);
    RawClient c(r.port);
    std::string out;
    for (uint32_t i = 0; i < 20; ++i) {
        const uint32_t id = 1 + 2 * i;
        c.request(id, "POST", "/early", false, "10");
        out.clear();
        h2::FrameWriter(out).rst_stream(id, h2::ErrorCode::cancel);
        c.send(out);
    }
    for (uint32_t i = 20; i < 28; ++i) {
        const uint32_t id = 1 + 2 * i;
        c.request(id, "POST", "/early", false, "10");
        c.data(id, 10, true);
        auto got = c.next([id](auto& g) { return g.type == h2::FrameType::data && g.stream == id; }, 30000ms);
        ASSERT_TRUE(got.has_value()) << i;
    }
}

// A response's body blocks go out in place (the connection's write takes
// them where they lie, no copy into its output) and back to the worker's
// pool only once that write is done: many streams at once on one
// connection, each body its own bytes, across blocks and frames, the pool
// taking and giving all the time; every body whole and its own, over h2c
// and TLS
TEST(H2Server_Tests, BodiesSentInPlaceStayTheirOwn) {
    auto body_of = [](size_t seed, size_t n) {
        std::string s(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            s[i] = char((seed * 131 + i * (seed % 7 + 1)) % 251);
        }
        return s;
    };
    auto server = [body_of] {   // one a run: a server closed is not served again
        net::http::server s;
        s.h2c = true;
        s.route("GET /pattern", [body_of](net::http::request r, net::http::response_writer w) {
            const size_t seed = size_t(std::atol(std::string(r.query("seed").as_string_view()).c_str()));
            const size_t n = 5000 + seed * 977 % 60000;
            std::string b = body_of(seed, n);
            const size_t third = n / 3;
            w.write(sgcl::string(b.substr(0, third)));
            w.write(sgcl::string(b.substr(third, third)));
            w.write(sgcl::string(b.substr(2 * third)));
        });
        return s;
    };
    for (bool secure : {false, true}) {
        SCOPED_TRACE(secure ? "tls" : "h2c");
        Running r(server(), secure);
        net::http::client c;
        c.timeout = 30s;   // a net (RULES, tests under load), not a measure
        if (secure) {
            c.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
            c.tls.server_name = sgcl::string("localhost");
        } else {
            c.h2c = true;
        }
        const std::string base = (secure ? "https://127.0.0.1:" : "http://127.0.0.1:") + std::to_string(r.port) + "/pattern?seed=";
        for (size_t round = 0; round < 4; ++round) {
            std::vector<async::task<expected<net::http::response, io::error>>> tasks;
            for (size_t k = 0; k < 64; ++k) {
                tasks.push_back(c.async_get(sgcl::string(base + std::to_string(round * 64 + k))));
                (void)tasks.back().spawn();   // the task kept in tasks and waited below: the handle spawn returns is that one
            }
            vector<expected<net::http::response, io::error>> results;
            for (auto& t : tasks) {
                results.push_back(t.wait());   // every one waited before any check returns
            }
            for (size_t k = 0; k < results.size(); ++k) {
                auto& res = results[k];
                ASSERT_TRUE(res) << std::string(res.error().message().as_string_view());
                EXPECT_EQ(res->proto(), "HTTP/2.0");
                const size_t seed = round * 64 + k;
                auto text = res->text();
                ASSERT_TRUE(text);
                const std::string want = body_of(seed, 5000 + seed * 977 % 60000);
                const std::string got(text->as_string_view());
                ASSERT_EQ(got.size(), want.size()) << seed;
                EXPECT_TRUE(got == want) << "stream of seed " << seed << ": another body's bytes";
            }
        }
    }
}

// DESIGN 408: a writer kept past the end of its stream's response: its
// writes go nowhere, a flush is io::errc::closed, and the connection's
// next stream is answered whole
TEST(H2Server_Tests, AWriterUsedAfterTheResponseEnded) {
    async::event go, done;
    static std::atomic<int> flushed{-1};
    net::http::server s;
    s.h2c = true;
    s.route("/first", [go, done](net::http::request, net::http::response_writer w) {
        w.write("first");
        async::go([](net::http::response_writer w, async::event go, async::event done) -> async::task<> {
            co_await go;
            w.set_header("X-Late", "1");
            w.write("late");
            w.error(503, "late");
            auto f = co_await w.async_flush();
            flushed = f ? 0 : int(f.error().code() == io::errc::closed);
            done.set();
        }(w, go, done));
    });
    s.route("/second", [](net::http::request, net::http::response_writer w) { w.write("second"); });
    Running r(s, false);
    net::http::client c;
    c.h2c = true;
    const std::string base = "http://127.0.0.1:" + std::to_string(r.port);
    auto first = c.get(sgcl::string(base + "/first"));
    ASSERT_TRUE(first);
    EXPECT_EQ(first->proto(), "HTTP/2.0");
    EXPECT_EQ(*first->text(), "first");
    go.set();
    done.wait();
    EXPECT_EQ(flushed.load(), 1);
    auto second = c.get(sgcl::string(base + "/second"));
    ASSERT_TRUE(second) << std::string(second.error().message().as_string_view());
    EXPECT_EQ(second->status(), 200);
    EXPECT_EQ(second->header("x-late"), "");
    EXPECT_EQ(*second->text(), "second");
}

// DESIGN 408: a file of the body that cannot be read (a directory), with
// nothing sent yet: 500 on the stream, as over HTTP/1.1
TEST(H2Server_Tests, AFileThatCannotBeReadIs500) {
    net::http::server s;
    s.h2c = true;
    static std::atomic<int> reported{0};
    reported = 0;                                               // each --gtest_repeat iteration counts its own (pitfall 19)
    s.on_error = [](const sgcl::string& line) { reported += line.as_string_view().find("wrote a file that failed") != std::string_view::npos; };
    const std::string dir = sgcl_test::temp_root().string();
    s.route("/dir", [dir](net::http::request, net::http::response_writer w) {
        auto f = io::open(sgcl::string(dir));
        if (f) {
            w.write(*f);
        }
    });
    Running r(s, false);
    net::http::client c;
    c.h2c = true;
    auto res = c.get(sgcl::string("http://127.0.0.1:" + std::to_string(r.port) + "/dir"));
    ASSERT_TRUE(res) << std::string(res.error().message().as_string_view());
    EXPECT_EQ(res->proto(), "HTTP/2.0");
    EXPECT_EQ(res->status(), 500);
    EXPECT_EQ(*res->text(), "Internal Server Error\n");
    EXPECT_EQ(reported.load(), 1);
}

namespace {
    // AHandlerTheCloseStoppedAnswersNothing's: the test's client, read by
    // the hook on the test's own thread (close() calls it there), and
    // whether the stream's response came on it while close() was held
    RawClient* close_hook_client = nullptr;
    bool close_hook_answered = false;

    // close() held between its two steps: the frames that come until the
    // stream's HEADERS or the connection's end. With the connections
    // closed first that is the end at once; with the stop signalled first
    // (the old order) the handler woken by it answers on a connection still
    // open, and its HEADERS come here (30 s at most, a net)
    void read_while_close_is_held() {
        close_hook_answered = close_hook_client->next([](auto& g) { return g.type == h2::FrameType::headers && g.stream == 1; }, 30000ms).has_value();
    }
}

// close() closes the connections, then signals the requests' stop, over
// HTTP/2 as over HTTP/1.1: the handler a stop wakes finds its connection
// closed, and its flushed response never reaches the client. On the old
// order (the stop first) its HEADERS came every time
TEST(H2Server_Tests, AHandlerTheCloseStoppedAnswersNothing) {
    close_hook_answered = false;
    std::atomic<bool> entered{false}, ended{false};
    net::http::server s;
    s.h2c = true;
    s.route("/wait", [&](net::http::request req, net::http::response_writer w) -> async::task<> {
        entered = true;
        co_await req.stop().stopped();
        w.write("answered");
        (void)co_await w.async_flush();
        ended = true;
    });
    Running r(s, false);
    RawClient c(r.port);
    c.request(1, "GET", "/wait", true);
    const auto limit = sgcl::clock::now() + 30s;   // nets for a handler never entered or never ended, not measures
    while (!entered && sgcl::clock::now() < limit) {
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(entered);
    close_hook_client = &c;
    net::http::detail::server_close_test_hook.store(&read_while_close_is_held);
    r.server.close();
    net::http::detail::server_close_test_hook.store(nullptr);
    close_hook_client = nullptr;
    while (!ended && sgcl::clock::now() < limit) {   // the handler done before the test ends (pitfall 19)
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_TRUE(ended);
    EXPECT_FALSE(close_hook_answered);
    EXPECT_FALSE(c.next([](auto& g) { return g.type == h2::FrameType::headers && g.stream == 1; }, 2000ms).has_value());
}

namespace {
    // What a handler of the close tests below saw: its flushes that went,
    // and the error that ended it (0 none yet, 1 io::errc::closed, 2 another)
    struct CloseSeen {
        std::atomic<int> sent{0};
        std::atomic<int> ended{0};
    };
}

// close() over HTTP/2 while a handler writes, its client neither resetting
// the stream nor closing its end: the connection's end resets the stream for
// its handler, and the handler's next flush fails with io::errc::closed
// (close.md), so the handler ends. On aa06cfd8b its flushes went on
// succeeding: the end reset the stream for the handler alone, the HTTP/2
// machine still had it open, and what the handler flushed piled up in an
// output nothing wrote any more, up to its mark of 1 MiB (here minutes of
// an event every 10 ms), its connection, request and writer alive with it
// (DESIGN 1620): the handler did not end within the net
TEST(H2Server_Tests, AHandlerThatWritesOnAfterTheCloseFindsItsWritesClosed) {
    tracked_ptr seen = make_tracked<CloseSeen>();
    net::http::server s;
    s.h2c = true;
    s.route("/forever", [seen](net::http::request, net::http::response_writer w) -> async::task<> {
        for (;;) {
            w.write("data: event\n\n");
            auto f = co_await w.async_flush();
            if (!f) {
                seen->ended = f.error().code() == io::errc::closed ? 1 : 2;
                co_return;
            }
            ++seen->sent;
            co_await async::sleep(10ms);
        }
    });
    Running r(s, false);
    RawClient c(r.port);
    c.request(1, "GET", "/forever", true);
    ASSERT_TRUE(test_wait::eventually([&] { return seen->sent.load() >= 2; })) << "the handler did not write";
    r.server.close();
    EXPECT_TRUE(test_wait::eventually([&] { return seen->ended.load() != 0; })) << "the handler's writes went on after the close: " << seen->sent.load() << " flushes";
    EXPECT_EQ(seen->ended.load(), 1) << "the handler's write failed with another error than io::errc::closed";
    (void)c.c.close();
}

// close() over HTTP/2 while a handler waits for a body its client never
// ends: the handler's read ends with io::errc::closed (close.md), as over
// HTTP/1.1. On aa06cfd8b it ended with the stream's reset (ECONNRESET), the
// error of a peer that reset its stream (DESIGN 1620)
TEST(H2Server_Tests, AHandlerReadingWhenTheServerClosesGetsClosed) {
    tracked_ptr seen = make_tracked<CloseSeen>();
    net::http::server s;
    s.h2c = true;
    s.route("POST /upload", [seen](net::http::request r, net::http::response_writer w) -> async::task<> {
        ++seen->sent;
        auto body = co_await r.async_bytes();
        seen->ended = body ? 2 : body.error().code() == io::errc::closed ? 1 : 2;
        w.write("read\n");
    });
    Running r(s, false);
    RawClient c(r.port);
    c.request(1, "POST", "/upload", false);
    c.data(1, 100, false);
    ASSERT_TRUE(test_wait::eventually([&] { return seen->sent.load() == 1; })) << "the handler did not start";
    r.server.close();
    ASSERT_TRUE(test_wait::eventually([&] { return seen->ended.load() != 0; })) << "the handler's read did not end";
    EXPECT_EQ(seen->ended.load(), 1) << "the handler's read ended with another error than io::errc::closed";
    (void)c.c.close();
}

namespace {
    // TheClientGoneIsNeverClosed's: what ended a handler, by the error's
    // code (0 not yet)
    enum GoneEnd : int { gone_not_yet = 0, gone_closed = 1, gone_reset = 2, gone_pipe = 3, gone_other = 4 };

    int ended_by(const io::error& e) {
        if (e.code() == io::errc::closed) {
            return gone_closed;
        }
        if (e.code() == std::errc::connection_reset) {
            return gone_reset;
        }
        if (e.code() == std::errc::broken_pipe) {
            return gone_pipe;
        }
        return gone_other;
    }
}

// The client gone (its socket closed, no RST_STREAM) while its handler
// writes: the handler's write fails with the connection's error, the
// stream's reset or the error of the server's write that failed (the socket's:
// a broken pipe or a reset), never io::errc::closed, which says the server
// closed the connection (the server's page, "The connection's end"). Tight:
// every window granted and the handler flushing 16 KB without a pause, so
// that the server's writer is writing when the client goes, its write
// failing; slow: a flush in 10 ms, the writer idle when the client goes (the
// control). 20 connections each. On 20de15398 the end took the connection's
// closed state for the server's act, and the writer's own close after its
// failed write set it: io::errc::closed in 17 and in 4 of 20 tight runs, a
// reset in the rest (the review of DESIGN 1620's package, its probe's form)
TEST(H2Server_Tests, TheClientGoneIsNeverClosed) {
    for (int tight = 0; tight < 2; ++tight) {
        int counts[5] = {};
        for (int i = 0; i < 20; ++i) {
            tracked_ptr seen = make_tracked<CloseSeen>();
            net::http::server s;
            s.h2c = true;
            s.route("/g", [seen, tight](net::http::request, net::http::response_writer w) -> async::task<> {
                for (;;) {
                    w.write(sgcl::string(std::string(tight ? 16384 : 16, 'g')));
                    auto f = co_await w.async_flush();
                    if (!f) {
                        seen->ended = ended_by(f.error());
                        co_return;
                    }
                    ++seen->sent;
                    if (!tight) {
                        co_await async::sleep(10ms);
                    }
                }
            });
            Running r(s, false);
            {
                RawClient c(r.port);
                std::string open;
                h2::Setting wide{uint16_t(h2::SettingId::initial_window_size), h2::LargestWindow};
                h2::FrameWriter(open).settings(&wide, 1);
                h2::FrameWriter(open).window_update(0, h2::LargestWindow - h2::DefaultWindow);
                c.send(open);
                c.request(1, "GET", "/g", true);
                ASSERT_TRUE(test_wait::eventually([&] { return seen->sent.load() >= 3; })) << "the handler did not write";
                (void)c.c.close();
            }
            ASSERT_TRUE(test_wait::eventually([&] { return seen->ended.load() != gone_not_yet; })) << "the handler never ended after its client went";
            ++counts[seen->ended.load()];
        }
        const char* form = tight ? "tight" : "slow";
        EXPECT_EQ(counts[gone_closed], 0) << form << ": io::errc::closed for a client gone (reset " << counts[gone_reset] << ", broken pipe "
                                     << counts[gone_pipe] << ", another " << counts[gone_other] << ")";
        EXPECT_EQ(counts[gone_other], 0) << form;
    }
}

namespace {
    // ALateLinkIsNeverServed's: a connection's task held before its link
    // until close() has collected the list (the close hook lets it go)
    std::atomic<bool> link_held{false}, link_released{false};

    void hold_the_link() {
        link_held = true;
        const auto limit = sgcl::clock::now() + 30s;   // a net for a close() that never comes, not a measure
        while (!link_released && sgcl::clock::now() < limit) {
            std::this_thread::yield();
        }
    }

    void release_the_link() {
        link_released = true;
    }
}

// A connection accepted before close() whose task links it into the
// server's list only after close() has collected that list: refused at the
// link and closed at once, not a frame sent. The old code linked it and its
// HTTP/2 machine (ALPN h2) began: the request was not served (the first
// look, with nothing read, saw the shutdown), but a closed server sent
// SETTINGS, WINDOW_UPDATE and GOAWAY before the close. The hooks fix the
// order: the link held until close() has collected
TEST(H2Server_Tests, ALateLinkIsNeverServed) {
    link_held = false;
    link_released = false;
    net::http::server s;
    s.route("/hello", [](net::http::request, net::http::response_writer w) { w.write("answered"); });
    Running r(s, true);
    net::http::detail::server_link_test_hook.store(&hold_the_link);
    net::tls::config tc;
    tc.server_name = "localhost";
    tc.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
    tc.alpn = {sgcl::string("h2")};
    auto tls = net::tls::connect(sgcl::string("127.0.0.1:" + std::to_string(r.port)), tc);
    ASSERT_TRUE(tls) << std::string(tls.error().message().as_string_view());
    auto st = net::tls::state_of(*tls);
    ASSERT_TRUE(st);
    EXPECT_EQ(st->alpn, "h2");
    RawClient c(*tls);
    // the preface, the SETTINGS and the request in one write (one TLS
    // record), as a client may send them: the server's first read has
    // the request whole, nothing left to an idle look
    std::string first(h2::Preface, h2::PrefaceSize);
    h2::FrameWriter(first).settings(nullptr, 0);
    first += c.request_frame(1, "GET", "/hello", true);
    c.send(first);
    const auto limit = sgcl::clock::now() + 30s;   // a net for a connection never accepted, not a measure
    while (!link_held && sgcl::clock::now() < limit) {
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(link_held);   // accepted, its task at the link
    net::http::detail::server_close_test_hook.store(&release_the_link);
    r.server.close();
    net::http::detail::server_close_test_hook.store(nullptr);
    net::http::detail::server_link_test_hook.store(nullptr);
    auto frame = c.next([](auto&) { return true; }, 30000ms);   // any frame of the server's; nullopt at the connection's end
    EXPECT_FALSE(frame.has_value()) << "a frame of type " << (frame ? int(frame->type) : -1) << " from a closed server";
    c.c.set_read_deadline(sgcl::clock::now() + 30s);   // a net, not a measure
    char buf[256];
    auto end = c.c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof(buf)));
    EXPECT_TRUE(end ? *end == 0 : !end.error().is_timeout()) << "the connection left open";
}

// DESIGN 408: a stream reset by the client in the middle of its body: the
// handler's read gives connection_reset, the connection serves the next
// stream. A DATA frame of exactly SETTINGS_MAX_FRAME_SIZE (2^14) is read;
// one byte more is the connection's FRAME_SIZE_ERROR
TEST(H2Server_Tests, AResetMidBodyAndFramesAtTheMaxSize) {
    static std::atomic<int> read_result{-1};
    static std::atomic<bool> reading{false};
    read_result = -1;                                           // each --gtest_repeat iteration waits on its own (pitfall 19)
    reading = false;
    auto s = timed();
    s.route("POST /read", [](net::http::request r, net::http::response_writer w) -> async::task<> {
        reading = true;
        auto body = co_await r.async_bytes();
        read_result = body ? 0 : int(body.error().code() == std::errc::connection_reset);
        w.write("read\n");
    });
    Running r(s, false);
    RawClient c(r.port);
    c.request(1, "POST", "/read", false);
    c.data(1, 100, false);
    ASSERT_TRUE(test_wait::eventually([] { return reading.load(); }));   // the handler reads: the reset comes in the middle
    std::this_thread::sleep_for(20ms);
    std::string rst;
    h2::FrameWriter(rst).rst_stream(1, h2::ErrorCode::cancel);
    c.send(rst);
    EXPECT_TRUE(test_wait::eventually([] { return read_result.load() >= 0; }));
    EXPECT_EQ(read_result.load(), 1);
    c.request(3, "POST", "/whole", false, "16384");
    c.data(3, h2::DefaultMaxFrameSize, true);
    auto whole = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 3; }, 30000ms);
    ASSERT_TRUE(whole.has_value());
    EXPECT_EQ(whole->payload, "got 16384\n");
    c.request(5, "POST", "/whole", false);
    c.data(5, h2::DefaultMaxFrameSize + 1, true);
    auto away = c.next([](auto& g) { return g.type == h2::FrameType::goaway; }, 30000ms);
    ASSERT_TRUE(away.has_value());
    EXPECT_EQ(away->code, uint32_t(h2::ErrorCode::frame_size_error));
}

// DESIGN 408: max_concurrent_streams of 0 is taken as 1 (a server that
// took no stream would answer nothing): streams in turn, each answered
TEST(H2Server_Tests, MaxConcurrentStreamsZeroIsOne) {
    auto s = handlers();
    s.max_concurrent_streams = 0;
    Running r(s, false);
    net::http::client c;
    c.h2c = true;
    for (int i = 0; i < 3; ++i) {
        auto res = c.get(sgcl::string("http://127.0.0.1:" + std::to_string(r.port) + "/hello"));
        ASSERT_TRUE(res) << std::string(res.error().message().as_string_view());
        EXPECT_EQ(*res->text(), "hello over HTTP/2.0\n");
    }
}

namespace {
    // A stream that gives its text and then fails
    class FailingBody final : public io::mixin::reader<FailingBody> {
    public:
        using families = sgcl::families<io::family::reader>;

    public:
        explicit FailingBody(std::string s) : _text(std::move(s)), _s(_text) {}

        expected<size_t, io::error> read(span<byte> out) {
            if (_s.empty()) {
                return unexpected(io::error(std::make_error_code(std::errc::io_error), "read", "failing"));
            }
            size_t k = std::min(out.size(), _s.size());
            std::memcpy(out.data(), _s.data(), k);
            _s.remove_prefix(k);
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }

    private:
        std::string _text;   // its own: read after the expression that made it
        std::string_view _s;
    };
}

// DESIGN 408: a request body that fails half-way over HTTP/2: the send is
// the stream's error, the stream is reset, and the connection goes on with
// the next request
TEST(H2Server_Tests, ARequestBodyThatFailsHalfWay) {
    Running r(handlers(), false);
    net::http::client c;
    c.h2c = true;
    const std::string base = "http://127.0.0.1:" + std::to_string(r.port);
    net::http::request post("POST", sgcl::string(base + "/echo"));
    post.set_body(io::reader(make_tracked<FailingBody>(std::string(40000, 'x'))));
    auto failed = c.send(post);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code(), std::errc::io_error) << std::string(failed.error().message().as_string_view());
    net::http::request shorter("POST", sgcl::string(base + "/echo"));
    shorter.set_body(io::reader(make_tracked<io::buffer>("abc")), 10);   // ends before its length
    auto cut = c.send(shorter);
    ASSERT_FALSE(cut);
    EXPECT_EQ(cut.error().code(), io::errc::unexpected_eof) << std::string(cut.error().message().as_string_view());
    auto next = c.post(sgcl::string(base + "/echo"), "text/plain", "after");
    ASSERT_TRUE(next) << std::string(next.error().message().as_string_view());
    EXPECT_EQ(next->proto(), "HTTP/2.0");
    EXPECT_EQ(*next->text(), "after");
}

// CVE-2019-9517 (DESIGN 540): a client that opens its windows wide and sends
// requests without ever reading. Once its unwritten output reaches
// OutputHighWater the server starts no more handlers and the handlers' DATA
// wait: the output a connection holds stays near the mark (before: every
// answer to every request gathered, a kilobyte for each thirteen bytes sent).
// The streams are many here (max_concurrent_streams 20 000), so that the
// requests are taken, not refused: refusals would end the connection by the
// count of control frames before the answers piled up. When the client reads,
// every answer comes, the requests held at the mark started by the writer
TEST(H2Server_Tests, APeerThatDoesNotReadHoldsLittleOutput) {
    auto s = handlers();
    s.max_concurrent_streams = 20000;
    s.route("GET /kilo", [](net::http::request, net::http::response_writer w) {
        w.write(sgcl::string(std::string(1024, 'k')));
    });
    Running r(s, false);
    h2::output_high.store(0);
    RawClient c(r.port);
    std::string open;
    h2::Setting wide{uint16_t(h2::SettingId::initial_window_size), h2::LargestWindow};
    h2::FrameWriter(open).settings(&wide, 1);
    h2::FrameWriter(open).settings_ack();
    h2::FrameWriter(open).window_update(0, h2::LargestWindow - h2::DefaultWindow);
    c.send(open);
    const size_t requests = 15000;
    uint32_t id = 1;
    size_t sent = 0;
    bool blocked = false;
    while (sent < requests && !blocked) {
        std::string batch;
        while (batch.size() < 65536 && sent < requests) {
            std::string b;
            c.enc.encode(b, ":method", "GET");
            c.enc.encode(b, ":scheme", "http");
            c.enc.encode(b, ":authority", "localhost");
            c.enc.encode(b, ":path", "/kilo");
            h2::FrameWriter(batch).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
            id += 2;
            ++sent;
        }
        c.c.set_write_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure: a reader that stopped blocks here
        blocked = !c.c.write(span<const byte>(reinterpret_cast<const byte*>(batch.data()), batch.size()));
    }
    EXPECT_EQ(sent, requests);   // the server goes on reading: its reader does not stop
    // what the server read, answered as far as it goes: awaited until the
    // answers reach half the mark (30 s a net, times a sanitizer's slowdown:
    // RULES, tests under load), then a while more, for the mark to
    // show it holds (a window in which the output must not pass it)
    (void)test_wait::eventually([] { return h2::output_high.load() >= (size_t(512) << 10); });
    std::this_thread::sleep_for(300ms);
    const size_t high = h2::output_high.load();
    EXPECT_LT(high, h2::OutputHighWater + (size_t(512) << 10)) << high << " bytes of output held for " << sent << " requests";
    EXPECT_GE(high, size_t(512) << 10);   // the answers did pile up to the mark: the case was reached
    // the client reads now: every answer comes, no GOAWAY
    c.c.set_write_deadline(time_point());
    size_t body = 0;
    bool goaway = false;
    auto last = c.next([&](auto& g) {
        if (g.type == h2::FrameType::data) {
            body += g.payload.size();
        }
        goaway = goaway || g.type == h2::FrameType::goaway;
        return goaway || body >= requests * 1024;
    }, 30000ms);
    ASSERT_TRUE(last.has_value());
    EXPECT_FALSE(goaway);
    EXPECT_EQ(body, requests * 1024);
}

// The mark does not cut a large response: 8 MB to a client that reads,
// through the waits for the output to go down, whole and in order
TEST(H2Server_Tests, ALargeResponseThroughTheOutputMark) {
    auto s = handlers();
    s.route("GET /eight", [](net::http::request, net::http::response_writer w) -> async::task<> {
        std::string piece(1 << 20, 'a');
        for (int i = 0; i < 8; ++i) {
            for (auto& ch : piece) {
                ch = char('a' + i);
            }
            w.write(sgcl::string(piece));
            if (!co_await w.async_flush()) {
                co_return;
            }
        }
    });
    s.route("GET /whole", [](net::http::request, net::http::response_writer w) {
        w.write(sgcl::string(std::string(size_t(5) << 20, 'w')));   // one write of 5 MB, sent past the mark in steps
    });
    Running r(s, false);
    net::http::client c;
    c.h2c = true;
    c.timeout = std::chrono::seconds(30);   // a stall fails, not hangs
    const std::string base = "http://127.0.0.1:" + std::to_string(r.port);
    auto eight = c.get(sgcl::string(base + "/eight"));
    ASSERT_TRUE(eight) << std::string(eight.error().message().as_string_view());
    auto body = eight->text();
    ASSERT_TRUE(body);
    ASSERT_EQ(body->size(), size_t(8) << 20);
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(body->as_string_view()[size_t(i) << 20], char('a' + i));
        EXPECT_EQ(body->as_string_view()[(size_t(i + 1) << 20) - 1], char('a' + i));
    }
    auto whole = c.get(sgcl::string(base + "/whole"));
    ASSERT_TRUE(whole);
    auto wbody = whole->text();
    ASSERT_TRUE(wbody);
    EXPECT_EQ(wbody->size(), size_t(5) << 20);
}

namespace {
    // A request's HEADERS of the fields given, in their order, as a client
    // that does not check what it sends would write them
    void raw_request(RawClient& c, uint32_t id, const std::vector<std::pair<std::string, std::string>>& fields, bool end_stream) {
        std::string b;
        for (auto& [n, v] : fields) {
            c.enc.encode(b, n, v);
        }
        std::string out;
        h2::FrameWriter(out).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), end_stream, true);
        c.send(out);
    }
}

// RFC 9113 §8.2.1 and §8.3.1: a field HTTP/1.1's reader would refuse (a
// value with CR LF, a name with a space, a value with a space at its end),
// a pseudo-field of a value it may not have (:authority with NUL, :method
// not a token, :path "*" for a GET) is a malformed request, its stream's
// PROTOCOL_ERROR; it never reaches a handler. OPTIONS * passes; the
// connection serves on
TEST(H2Server_Tests, MalformedFieldsAreTheStreamsProtocolError) {
    std::atomic<int> handled = 0;
    auto s = timed();
    s.route("GET /seen", [&handled](net::http::request, net::http::response_writer w) {
        ++handled;
        w.write("seen\n");
    });
    Running r(s, false);
    RawClient c(r.port);
    using Fields = std::vector<std::pair<std::string, std::string>>;
    auto with = [](std::string name, std::string value) {
        return Fields{{":method", "GET"}, {":scheme", "http"}, {":authority", "localhost"}, {":path", "/seen"}, {std::move(name), std::move(value)}};
    };
    const std::vector<std::pair<const char*, Fields>> cases = {
        {"value with CR LF", with("x-a", "b\r\nInjected: 1")},
        {"value with NUL", with("x-a", std::string("b\0c", 3))},
        {"name with a space", with("x a", "b")},
        {"name with a colon", with("x:a", "b")},
        {"value with a space at its end", with("x-a", "b ")},
        {"value with a tab at its start", with("x-a", "\tb")},
        {":authority with NUL", {{":method", "GET"}, {":scheme", "http"}, {":authority", std::string("a\0b", 3)}, {":path", "/seen"}}},
        {":authority with a space", {{":method", "GET"}, {":scheme", "http"}, {":authority", "a b"}, {":path", "/seen"}}},
        {":method not a token", {{":method", "GE T"}, {":scheme", "http"}, {":authority", "localhost"}, {":path", "/seen"}}},
        {":path * with GET", {{":method", "GET"}, {":scheme", "http"}, {":authority", "localhost"}, {":path", "*"}}},
        {":path without /", {{":method", "GET"}, {":scheme", "http"}, {":authority", "localhost"}, {":path", "seen"}}},
        {":path with a space", {{":method", "GET"}, {":scheme", "http"}, {":authority", "localhost"}, {":path", "/se en"}}},
        {":scheme not a scheme", {{":method", "GET"}, {":scheme", "1http"}, {":authority", "localhost"}, {":path", "/seen"}}},
        {":authority empty", {{":method", "GET"}, {":scheme", "http"}, {":authority", ""}, {":path", "/seen"}}},
        {":authority a port alone", {{":method", "GET"}, {":scheme", "http"}, {":authority", ":443"}, {":path", "/seen"}}},
        {"Host not a host, no :authority", {{":method", "GET"}, {":scheme", "http"}, {":path", "/seen"}, {"host", "a b"}}},
        {"two Host fields, no :authority", {{":method", "GET"}, {":scheme", "http"}, {":path", "/seen"}, {"host", "a"}, {"host", "b"}}},
        {"te with a space", with("te", " trailers")},
        {"connection-specific field", with("keep-alive", "5")},
    };
    uint32_t id = 1;
    for (auto& [what, fields] : cases) {
        SCOPED_TRACE(what);
        raw_request(c, id, fields, true);
        auto g = c.next([id](auto& g) { return g.stream == id && (g.type == h2::FrameType::rst_stream || g.type == h2::FrameType::headers); }, 30000ms);
        ASSERT_TRUE(g.has_value());
        EXPECT_EQ(g->type, h2::FrameType::rst_stream);
        EXPECT_EQ(g->code, uint32_t(h2::ErrorCode::protocol_error));
        id += 2;
    }
    EXPECT_EQ(handled.load(), 0);
    // OPTIONS * is the asterisk's one use: answered, not reset
    raw_request(c, id, {{":method", "OPTIONS"}, {":scheme", "http"}, {":authority", "localhost"}, {":path", "*"}}, true);
    auto options = c.next([id](auto& g) { return g.stream == id && (g.type == h2::FrameType::rst_stream || g.type == h2::FrameType::headers); }, 30000ms);
    ASSERT_TRUE(options.has_value());
    EXPECT_EQ(options->type, h2::FrameType::headers);
    id += 2;
    // a tab inside a value, obs-text, an empty value: as HTTP/1.1 takes them
    raw_request(c, id, {{":method", "GET"}, {":scheme", "http"}, {":authority", "localhost:80"}, {":path", "/seen?a=1"}, {"x-a", "b\tc"}, {"x-b", "\xC3\xA9"}, {"x-c", ""}}, true);
    auto fine = c.next([id](auto& g) { return g.stream == id && (g.type == h2::FrameType::rst_stream || g.type == h2::FrameType::data); }, 30000ms);
    ASSERT_TRUE(fine.has_value());
    EXPECT_EQ(fine->type, h2::FrameType::data);
    EXPECT_EQ(fine->payload, "seen\n");
    EXPECT_EQ(handled.load(), 1);
}

// Trailers held to the same rules: a value with CR LF is the stream's
// PROTOCOL_ERROR (§8.1, §8.2.1)
TEST(H2Server_Tests, MalformedTrailerValueIsTheStreamsProtocolError) {
    Running r(timed(), false);
    RawClient c(r.port);
    c.request(1, "POST", "/whole", false);
    c.data(1, 4, false);
    std::string t;
    c.enc.encode(t, "x-sum", "1\r\nInjected: 1");
    std::string out;
    h2::FrameWriter(out).headers(1, reinterpret_cast<const uint8_t*>(t.data()), t.size(), true, true);
    c.send(out);
    auto rst = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(rst.has_value());
    EXPECT_EQ(rst->code, uint32_t(h2::ErrorCode::protocol_error));
}

namespace {
    // The connection's end awaited: a GOAWAY, or the close (the read ends
    // before its deadline); how long it took, and the GOAWAY's code
    struct End {
        bool ended = false;
        bool goaway = false;
        uint32_t code = 0;
        std::chrono::milliseconds after{0};
    };

    End await_end(RawClient& c, std::chrono::milliseconds within) {
        const auto began = std::chrono::steady_clock::now();
        auto g = c.next([](auto& g) { return g.type == h2::FrameType::goaway; }, within);
        End e;
        e.after = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began);
        e.goaway = g.has_value();
        e.code = g ? g->code : 0;
        e.ended = e.goaway || e.after < within - std::chrono::milliseconds(200);
        return e;
    }
}

// A request waiting for a handler (max_concurrent_streams 1, the one
// handler busy with a stream its client reset) whose body breaks its
// content-length is reset PROTOCOL_ERROR and forgotten: once the busy
// handler ends the connection has no stream, and idle_timeout closes it,
// though the client sends nothing more (the reader's wait is bounded from
// the last stream's end). A stream left behind held the connection open
// for good
TEST(H2Server_Tests, AQueuedRequestResetIsForgotten) {
    auto s = timed();
    s.max_concurrent_streams = 1;
    s.idle_timeout = 300ms;
    // the busy handler, held until the test lets it go (it slept 1.5 s,
    // and the test measured the connection's end against that)
    static std::atomic<bool> busy_started, release;
    busy_started = false;
    release = false;
    s.route("POST /busy", [](net::http::request, net::http::response_writer w) -> async::task<> {
        busy_started = true;
        co_await held_by(release);
        w.write("late\n");
    });
    Running r(s, false);
    Release let_go{release};
    RawClient c(r.port);
    c.request(1, "POST", "/busy", false);
    ASSERT_TRUE(test_wait::eventually([] { return busy_started.load(); }));   // started (not a sleep of 100 ms)
    std::string rst;
    h2::FrameWriter(rst).rst_stream(1, h2::ErrorCode::cancel);
    c.send(rst);                              // gone from the stream table, its handler still running
    c.request(3, "POST", "/whole", false, "1");
    c.data(3, 2, true);                       // past its length, while it waits its turn
    auto reset3 = c.next([](auto& g) { return g.type == h2::FrameType::rst_stream && g.stream == 3; }, 30000ms);
    ASSERT_TRUE(reset3.has_value());
    EXPECT_EQ(reset3->code, uint32_t(h2::ErrorCode::protocol_error));
    // not before the busy handler's end: while it is held the connection
    // stays (a window of five idle_timeouts in which it must not end; the
    // check was the end's time against the handler's 1.5 s)
    const End held = await_end(c, 1500ms);
    EXPECT_FALSE(held.ended) << "the connection was closed under a busy handler";
    // the handler let go: the connection has no stream, and idle_timeout
    // closes it (30 s a net, RULES, tests under load)
    release = true;
    const End end = await_end(c, 30000ms);
    EXPECT_TRUE(end.ended) << "the connection was not closed by idle_timeout";
    if (end.goaway) {
        EXPECT_EQ(end.code, uint32_t(h2::ErrorCode::no_error));
    }
}

// The last stream's end while the reader waits arms idle_timeout: a
// connection whose one request was answered, and whose client then says
// nothing, is closed after idle_timeout, not held until the client speaks
TEST(H2Server_Tests, IdleTimeoutAfterTheLastStreamWithoutAFrame) {
    auto s = timed();
    s.idle_timeout = 300ms;
    Running r(s, false);
    RawClient c(r.port);
    // the time from before the request: the handler's 1500 ms and then
    // idle_timeout's 300 ms both lie after it, so the bound below cannot
    // read short (from the body's arrival it could: idle_timeout is armed
    // at the response's end, before the client has read it)
    const auto began = std::chrono::steady_clock::now();
    c.request(1, "GET", "/late", true);   // answered after 1500 ms, the reader waiting meanwhile
    auto body = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(body.has_value());
    const End end = await_end(c, 30000ms);   // a net (RULES, tests under load), not a measure
    EXPECT_TRUE(end.ended) << "the connection was not closed by idle_timeout";
    if (end.goaway) {
        EXPECT_EQ(end.code, uint32_t(h2::ErrorCode::no_error));
    }
    EXPECT_GE(std::chrono::steady_clock::now() - began, 1750ms);   // idle_timeout after the handler's end, not at once
}

// RFC 7541 §4.2: the peer's SETTINGS lowered the header table to 0; the
// first block we send after it, a 431 the machine makes for a list past
// max_header_bytes, starts with the Dynamic Table Size Update a strict
// decoder requires (0x20)
TEST(H2Server_Tests, A431BlockStartsWithTheOwedTableSizeUpdate) {
    auto s = timed();
    s.max_header_bytes = 1024;
    Running r(s, false);
    RawClient c(r.port);
    std::string out;
    h2::Setting none{uint16_t(h2::SettingId::header_table_size), 0};
    h2::FrameWriter(out).settings(&none, 1);
    c.send(out);
    raw_request(c, 1, {{":method", "GET"}, {":scheme", "http"}, {":authority", "localhost"}, {":path", "/hello"}, {"x-big", std::string(4000, 'a')}}, true);
    auto h = c.next([](auto& g) { return g.type == h2::FrameType::headers && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(h.has_value());
    ASSERT_FALSE(h->payload.empty());
    EXPECT_EQ(uint8_t(h->payload[0]), 0x20);
    h2::Decoder strict;
    strict.set_max_table_size(0);   // a decoder that saw our table lowered: the update must come first
    auto block = strict.decode(span<const byte>(reinterpret_cast<const byte*>(h->payload.data()), h->payload.size()), 1 << 16);
    ASSERT_TRUE(block.has_value());
    EXPECT_EQ(block->fields.get(":status"), "431");
}

// RFC 9113 §8.2.1: a value with a space or a tab at either end is
// malformed over HTTP/2, so a handler's value is written without them (as
// HTTP/1.1's reader would have dropped them)
TEST(H2Server_Tests, ResponseValuesGoWithoutSpacesAtTheirEnds) {
    auto s = timed();
    s.route("GET /spaced", [](net::http::request, net::http::response_writer w) {
        w.set_header("X-T", " v w\t");
        w.write("ok");
    });
    Running r(s, false);
    RawClient c(r.port);
    c.request(1, "GET", "/spaced", true);
    auto h = c.next([](auto& g) { return g.type == h2::FrameType::headers && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(h.has_value());
    h2::Decoder d;
    auto block = d.decode(span<const byte>(reinterpret_cast<const byte*>(h->payload.data()), h->payload.size()), 1 << 16);
    ASSERT_TRUE(block.has_value());
    EXPECT_EQ(block->fields.get("x-t"), "v w");
}

// idle_timeout counts from the last stream's end, not from the last frame:
// a peer that sends a PING every 150 ms does not hold a connection without
// streams open past it
TEST(H2Server_Tests, PingsDoNotHoldAConnectionWithoutStreams) {
    auto s = timed();
    s.idle_timeout = 500ms;
    Running r(s, false);
    RawClient c(r.port);
    // the time from before the request, so that idle_timeout (armed at the
    // stream's end, before the client has read the body) lies after it
    const auto began = std::chrono::steady_clock::now();
    c.request(1, "GET", "/hello", true);
    auto body = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 1; }, 30000ms);
    ASSERT_TRUE(body.has_value());
    const uint8_t opaque[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    bool ended = false;
    uint32_t code = 0;
    // the end seen directly (ended), 30 s a net: held by the PINGs, the
    // connection never ends (RULES, tests under load; an upper bound
    // of 3 s went)
    while (!ended && std::chrono::steady_clock::now() - began < 30000ms) {
        std::string ping;
        h2::FrameWriter(ping).ping(opaque, false);
        (void)c.c.write(span<const byte>(reinterpret_cast<const byte*>(ping.data()), ping.size()));   // fails once the server closed
        const auto sent = std::chrono::steady_clock::now();
        auto g = c.next([](auto& g) { return g.type == h2::FrameType::goaway || g.type == h2::FrameType::ping; }, 300ms);
        if (g && g->type == h2::FrameType::goaway) {
            ended = true;
            code = g->code;
        } else if (!g && std::chrono::steady_clock::now() - sent < 250ms) {
            ended = true;   // the connection's end
        } else if (g) {
            std::this_thread::sleep_for(150ms);
        }
    }
    const auto took = std::chrono::steady_clock::now() - began;
    EXPECT_TRUE(ended) << "the PINGs held a connection without streams open";
    EXPECT_EQ(code, uint32_t(h2::ErrorCode::no_error));
    EXPECT_GE(took, 400ms);   // not before idle_timeout (500 ms)
}

// A reset of a stream not started and a new request in one read: the reset
// left the connection without streams (idle) for a moment; the new request's
// handler runs with the connection active again, so a graceful shutdown
// under it lets its response finish, then GOAWAY NO_ERROR. (A guard: the
// window it closes, between the handler's start and the reader's next pass,
// cannot be hit on purpose)
TEST(H2Server_Tests, AHandlerStartedInTheFeedOfAResetIsNotCutByShutdown) {
    auto s = timed();
    // /late, telling when it began
    static std::atomic<bool> late_started;
    late_started = false;
    s.route("GET /late-told", [](net::http::request, net::http::response_writer w) -> async::task<> {
        late_started = true;
        co_await async::after(1500ms);
        w.write("late\n");
    });
    Running r(s, false);
    RawClient c(r.port);
    c.request(1, "POST", "/early", false, "10");   // waits for its small body: not started
    std::this_thread::sleep_for(100ms);
    std::string both;
    h2::FrameWriter(both).rst_stream(1, h2::ErrorCode::cancel);
    std::string b;
    c.enc.encode(b, ":method", "GET");
    c.enc.encode(b, ":scheme", "http");
    c.enc.encode(b, ":authority", "localhost");
    c.enc.encode(b, ":path", "/late-told");
    h2::FrameWriter(both).headers(3, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
    c.send(both);
    // the handler of /late-told started (it answers after 1500 ms), seen
    // directly: after a sleep of 300 ms a loaded machine could shut down
    // before the server had read the request (RULES, tests under load)
    ASSERT_TRUE(test_wait::eventually([] { return late_started.load(); }));
    auto shutting = async::spawn(r.server.async_shutdown());
    auto late = c.next([](auto& g) { return g.type == h2::FrameType::data && g.stream == 3; }, 30000ms);
    ASSERT_TRUE(late.has_value()) << "shutdown closed the connection under a handler";
    EXPECT_EQ(late->payload, "late\n");
    (void)shutting.wait();   // the handler's end, then the connection's
}

// An answered request whose body came whole and was left unread (the
// handler answers after the body is in, never reading it): the stream is
// gone from the machine with the response's end, and its unread bytes go
// back to the connection's window at its reset. Four uploads of 512 KB, the
// connection's window 1 MB: each given back (WINDOW_UPDATE on stream 0), no
// FLOW_CONTROL_ERROR; kept, the third passed the window
TEST(H2Server_Tests, AnUnreadBodyOfAnAnsweredRequestIsGivenBack) {
    auto s = timed();
    // the handler of upload n answers once the test has let n go: after the
    // server acknowledged a PING sent behind the body, so the body is all in
    // by then, read by nobody (it slept 200 ms, which a loaded machine could
    // pass before the body was in: RULES, tests under load)
    static std::atomic<uint32_t> released;
    released = 0;
    s.route("POST /after", [](net::http::request r, net::http::response_writer w) -> async::task<> {
        const uint32_t n = uint32_t(std::atol(std::string(r.query("n").as_string_view()).c_str()));
        for (const auto until = sgcl::clock::now() + 60s; released.load() <= n && sgcl::clock::now() < until;) {
            co_await async::after(1ms);
        }
        w.write("after\n");
    });
    Running r(s, false);
    struct ReleaseAll {   // every handler let go at the scope's end, an early return included (pitfall 19)
        ~ReleaseAll() {
            released = ~uint32_t(0);
        }
    } let_go;
    RawClient c(r.port);
    const size_t half = size_t(512) << 10;
    std::vector<uint32_t> updates;
    bool goaway = false;
    auto watch = [&](const auto& g) {
        if (g.type == h2::FrameType::window_update && g.stream == 0) {
            updates.push_back(g.increment);
        }
        goaway = goaway || g.type == h2::FrameType::goaway;
    };
    const uint8_t mark[8] = {8, 8, 8, 8, 8, 8, 8, 8};
    for (uint32_t i = 0; i < 4; ++i) {
        SCOPED_TRACE(i);
        const uint32_t id = 1 + 2 * i;
        c.request(id, "POST", "/after?n=" + std::to_string(i), false, std::to_string(half));
        for (size_t at = 0; at < half; at += 16384) {
            c.data(id, 16384, at + 16384 == half);
        }
        std::string behind;
        h2::FrameWriter(behind).ping(mark, false);
        c.send(behind);
        auto in = c.next([&](auto& g) {
            watch(g);
            return goaway || g.type == h2::FrameType::ping;
        }, 30000ms);
        ASSERT_TRUE(in.has_value());
        ASSERT_FALSE(goaway) << "the connection's window shrank by the bodies left unread";
        released = i + 1;
        auto answer = c.next([&](auto& g) {
            watch(g);
            return goaway || (g.type == h2::FrameType::data && g.stream == id);
        }, 30000ms);
        ASSERT_TRUE(answer.has_value());
        ASSERT_FALSE(goaway) << "the connection's window shrank by the bodies left unread";
        EXPECT_EQ(answer->payload, "after\n");
    }
    std::string ping;
    const uint8_t opaque[8] = {9, 9, 9, 9, 9, 9, 9, 9};
    h2::FrameWriter(ping).ping(opaque, false);
    c.send(ping);
    auto ack = c.next([&](auto& g) {
        watch(g);
        return g.type == h2::FrameType::ping;
    }, 30000ms);
    ASSERT_TRUE(ack.has_value());
    uint64_t given = 0;
    for (size_t i = 1; i < updates.size(); ++i) {   // the first: the preface's
        given += updates[i];
    }
    EXPECT_GE(given, uint64_t(3) * half);
    EXPECT_LE(given, uint64_t(4) * half);
}

// Malformed DATA (past its content-length) and the client's RST_STREAM in
// one read: the reset gives back what the stream held, the malformed bytes
// among them, and they are not given back a second time after the feed.
// Eighty rounds of 8000 bytes, each one write (and so one read: a PING after
// it awaited first): what comes back on stream 0 is at most the 640 000
// bytes sent (given twice: past 1 MB)
TEST(H2Server_Tests, AMalformedBodyResetInTheSameReadIsCreditedOnce) {
    Running r(timed(), false);
    RawClient c(r.port);
    std::vector<uint32_t> updates;
    bool goaway = false;
    auto watch = [&](const auto& g) {
        if (g.type == h2::FrameType::window_update && g.stream == 0) {
            updates.push_back(g.increment);
        }
        goaway = goaway || g.type == h2::FrameType::goaway;
        return goaway || g.type == h2::FrameType::ping;
    };
    const uint8_t opaque[8] = {7, 7, 7, 7, 7, 7, 7, 7};
    const std::string body(8000, 'm');
    for (uint32_t i = 0; i < 80; ++i) {
        const uint32_t id = 1 + 2 * i;
        std::string b;
        c.enc.encode(b, ":method", "POST");
        c.enc.encode(b, ":scheme", "http");
        c.enc.encode(b, ":authority", "localhost");
        c.enc.encode(b, ":path", "/whole");
        c.enc.encode(b, "content-length", "1");
        std::string out;
        h2::FrameWriter w(out);
        w.headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), false, true);
        w.data(id, reinterpret_cast<const uint8_t*>(body.data()), body.size(), false);   // past the length of 1
        w.rst_stream(id, h2::ErrorCode::cancel);
        w.ping(opaque, false);
        c.send(out);
        auto ack = c.next([&](const auto& g) { return watch(g); }, 30000ms);
        ASSERT_TRUE(ack.has_value()) << i;
        ASSERT_FALSE(goaway) << i;
    }
    uint64_t given = 0;
    for (size_t i = 1; i < updates.size(); ++i) {   // the first: the preface's
        given += updates[i];
    }
    EXPECT_LE(given, uint64_t(80) * body.size());
    EXPECT_GE(given, uint64_t(512) << 10);   // half the window came back once: the case was reached
}

// --- memory (DESIGN 564, P-D) ----------------------------------------------------------------

namespace {
    // The process's malloc heap and the collector's live bytes with the
    // garbage gone (the server's workers do the work: only process-wide
    // counts see it): a wait for the workers, then the shared settle_heap()
    // (three cycles; two before DESIGN 1121), forced inline as it is: a
    // frame of its own would keep the stale words of the test's dead
    // frames, and a dropped connection with them (rules_lint W3)
    SGCL_ALWAYS_INLINE void settle_after_workers() {
        std::this_thread::sleep_for(100ms);
        settle_heap();
    }

    // The frames of `bytes` read until one matches; false at the end or past
    // 30 s, a net (RULES, tests under load), not a measure
    bool read_until(const net::connection& c, const std::function<bool(h2::FrameType, uint8_t, uint32_t)>& want) {
        std::string in;
        char buf[4096];
        c.set_read_deadline(sgcl::clock::now() + 30s);
        for (;;) {
            while (in.size() >= h2::FrameHeaderSize) {
                auto f = h2::parse_frame(reinterpret_cast<const uint8_t*>(in.data()), in.size(), h2::LargestMaxFrameSize);
                if (!f.has_value() || f->size == 0) {
                    break;
                }
                const bool done = want(f->frame.type(), f->frame.header.flags, f->frame.header.stream);
                in.erase(0, f->size);
                if (done) {
                    return true;
                }
            }
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!r || *r == 0) {
                return false;
            }
            in.append(buf, *r);
        }
    }
}

// What an idle HTTP/2 connection holds on the server (memory survey A1;
// the mem-per-unit benchmark's h2_idle): n connections, each a GET
// answered, then idle; the process's malloc heap after them against before
// them, per connection (a first round of as many connections, kept open,
// makes what the workers make once; the lesser of two rounds kept). The read buffer is io's block (8 KB)
// unless a frame larger than it came, the machine's tables and buffers
// follow what it holds (at most 4 KB after a GET: H2Connection_Tests.
// Memory_AnIdleConnectionHoldsLittle), the transport's own strings (the
// output taken, a field block encoded) and the allocator's rounding of
// some twenty blocks: 4 KB: 16 KB. Before: the read buffer reserved for a
// frame of 16 KB, the stream table for 250 streams (24 KB), the waiting
// queue for 1002 (4 KB), both HPACK tables at 4096 (19.5 KB) and a deque's
// block (4 KB): about 68 KB
TEST(H2Server_Tests, Memory_AnIdleConnectionHoldsLittle) {
    net::http::server s;
    s.h2c = true;
    s.route("GET /hello", [](net::http::request, net::http::response_writer w) {
        w.write("hello\n");
    });
    Running r(s, false);
    std::string hello(h2::Preface, h2::PrefaceSize);
    h2::FrameWriter(hello).settings(nullptr, 0);
    h2::FrameWriter(hello).settings_ack();
    {
        h2::Encoder e;
        std::string b;
        e.encode(b, ":method", "GET");
        e.encode(b, ":scheme", "http");
        e.encode(b, ":authority", "localhost");
        e.encode(b, ":path", "/hello");
        e.encode(b, "user-agent", "sgcl-test");
        h2::FrameWriter(hello).headers(1, reinterpret_cast<const uint8_t*>(b.data()), b.size(), true, true);
    }
    auto answered = [](h2::FrameType t, uint8_t flags, uint32_t stream) {
        return stream == 1 && (t == h2::FrameType::data || t == h2::FrameType::headers) && (flags & h2::flag::end_stream);
    };
    const auto bytes = span<const byte>(reinterpret_cast<const byte*>(hello.data()), hello.size());
    auto open = [&](sgcl::vector<net::connection>& all, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            auto c = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(r.port)));
            ASSERT_TRUE(c);
            ASSERT_TRUE(c->write(bytes));
            ASSERT_TRUE(read_until(*c, answered)) << i;
            all.push_back(*c);
        }
    };
    const size_t n = 32;
    sgcl::vector<net::connection> warm;
    open(warm, n);   // the workers' pools and caches, the server's first allocations
    // two rounds of n more, the lesser kept: a round that happens to take
    // a new block of the managed heap's page headers (64 KiB, kept by the
    // engine for good: 2 KB a connection) is not the connections' cost
    long long heap = LLONG_MAX;
    sgcl::vector<net::connection> idle;
    for (int round = 0; round < 2; ++round) {
        settle_after_workers();
        const size_t heap0 = memory_meter::process_heap_in_use();
        open(idle, n);
        settle_after_workers();
        heap = std::min(heap, ((long long)memory_meter::process_heap_in_use() - (long long)heap0) / (long long)n);
    }
    std::printf("h2 server: an idle connection holds %lld B of malloc heap\n", heap);
    // Under the address sanitizer the slots carry a redzone (page_info.h:
    // SlotSize), the connections' objects take more pages, and rounds take
    // more blocks of page headers: each one 64 KiB / n = 2 KB a connection,
    // the steps of the figures (measured 2026-10-16, ASan alone, 60 runs:
    // 10.3 KB in 40, 12.4 KB in 10, 14.4 KB in 10; once in about 90 runs
    // past 16 KB, both rounds three blocks). There three blocks are allowed
    // over the bound: 22 KB, a third of the 68 KB before
#if defined(SGCL_ASAN)
    const long long header_blocks = 3 * (64LL << 10) / (long long)n;
#else
    const long long header_blocks = 0;
#endif
    EXPECT_LE(heap, (16LL << 10) + header_blocks);
    EXPECT_EQ(idle.size(), 2 * n);
}

// A body of unknown length read whole (request::text, an HTTP/2 POST
// without content-length) holds little before its bytes come (memory
// survey, mem-per-unit A6): n streams on one connection whose handlers
// wait in async_text; the process's malloc heap per stream (a first round
// on a connection of its own, served whole, makes what the workers make
// once; the lesser of two rounds after it kept). Its first room is what came, at least 512 bytes (Go's
// io.ReadAll): 512 B, and what else a waiting stream holds unmanaged,
// about 1 KB (the mem-per-unit benchmark's h2_stream: 8.8 KB of malloc a
// stream, 8 KB of it this room, on the base; 0.7 KB in all measured here
// with the room of 512): 2 KB. Before: io's block of 8 KB before any byte
TEST(H2Server_Tests, Memory_ABodyOfUnknownLengthWaitsWithLittle) {
    std::atomic<int> waiting{0};
    std::atomic<int> got{0};
    net::http::server s;
    s.h2c = true;
    s.route("POST /gather", [&](net::http::request r, net::http::response_writer w) -> async::task<> {
        waiting.fetch_add(1);
        auto text = co_await r.async_text();
        got.fetch_add(text && *text == "body" ? 1 : 0);
        w.write("ok");
    });
    Running r(s, false);
    const size_t n = 200;   // within the default max_concurrent_streams (250)
    // The streams' HEADERS (no content-length, no END_STREAM) and then
    // their bodies, made before anything is measured
    auto frames = [&](RawClient& c, std::string& heads, std::string& bodies) {
        for (size_t i = 0; i < n; ++i) {
            const uint32_t id = uint32_t(1 + 2 * i);
            std::string b;
            c.enc.encode(b, ":method", "POST");
            c.enc.encode(b, ":scheme", "http");
            c.enc.encode(b, ":authority", "localhost");
            c.enc.encode(b, ":path", "/gather");
            h2::FrameWriter(heads).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), false, true);
            h2::FrameWriter(bodies).data(id, reinterpret_cast<const uint8_t*>("body"), 4, true);
        }
    };
    auto wait_for = [](std::atomic<int>& count, int want) {   // 30 s a net (eventually.h), not a measure
        (void)test_wait::eventually([&] { return count.load() >= want; });
        return count.load() == want;
    };
    // round 0 makes what the workers make once; of rounds 1 and 2 the
    // lesser is kept (a round that takes a new block of the managed heap's
    // page headers, 64 KiB kept by the engine for good, is not the streams')
    long long heap = LLONG_MAX;
    for (int round = 0; round < 3; ++round) {
        waiting.store(0);
        got.store(0);
        RawClient c(r.port);
        std::string heads;
        std::string bodies;
        frames(c, heads, bodies);
        settle_after_workers();
        const size_t heap0 = memory_meter::process_heap_in_use();
        c.send(heads);
        ASSERT_TRUE(wait_for(waiting, int(n)));
        settle_after_workers();
        if (round > 0) {
            heap = std::min(heap, ((long long)memory_meter::process_heap_in_use() - (long long)heap0) / (long long)n);
        }
        c.send(bodies);
        ASSERT_TRUE(wait_for(got, int(n)));
    }
    std::printf("h2 server: a stream waiting for a body of unknown length holds %lld B of malloc heap\n", heap);
    EXPECT_LE(heap, 2048LL);
}

// Frames larger than io's block both ways once a connection has idled
// (its read buffer given back to 8 KB): a HEADERS of 15 KB and DATA at the
// largest frame (16 KB) after an idle spell are read whole, and the
// connection serves on
TEST(H2Server_Tests, FramesLargerThanTheReadBlockAfterIdle) {
    std::atomic<size_t> body{0};
    net::http::server s;
    s.h2c = true;
    s.route("POST /up", [&](net::http::request r, net::http::response_writer w) -> async::task<> {
        auto b = co_await r.async_bytes();
        body.store(b ? b->size() : 0);
        w.write("up");
    });
    Running r(s, false);
    RawClient c(r.port);
    for (uint32_t round = 0; round < 3; ++round) {
        const uint32_t id = 1 + 2 * round;
        std::string b;
        c.enc.encode(b, ":method", "POST");
        c.enc.encode(b, ":scheme", "http");
        c.enc.encode(b, ":authority", "localhost");
        c.enc.encode(b, ":path", "/up");
        c.enc.encode(b, "x-large", std::string(15000 - round, char('a' + round)));   // not indexed: the block is 15 KB each time
        std::string out;
        h2::FrameWriter(out).headers(id, reinterpret_cast<const uint8_t*>(b.data()), b.size(), false, true);
        const std::string data(h2::DefaultMaxFrameSize, 'u');
        for (int k = 0; k < 3; ++k) {
            h2::FrameWriter(out).data(id, reinterpret_cast<const uint8_t*>(data.data()), data.size(), k == 2);
        }
        c.send(out);
        auto done = c.next([&](const auto& g) { return g.stream == id && g.type == h2::FrameType::data; }, 30000ms);
        ASSERT_TRUE(done.has_value()) << round;
        EXPECT_EQ(done->payload, "up");
        EXPECT_EQ(body.load(), 3 * h2::DefaultMaxFrameSize);
        std::this_thread::sleep_for(50ms);   // idle: no stream, the read buffer back to its block
    }
}

// The read buffer of a connection (wire_room.h): io's block (8 KB) at
// first; full with a frame that is not whole at its front, grown to that
// frame (9 + 16 384 bytes); a frame whose length claims 16 MB (our
// SETTINGS_MAX_FRAME_SIZE at its largest) with 8 KB come takes the bytes
// come and 64 KiB more (IngressReserve), not 16 MB; a buffer not full, or
// one holding fewer than a frame header, does not grow; with nothing
// buffered, back to 8 KB (with something buffered it stays)
TEST(H2Server_Tests, ReadBufferGrowsToAFrameAndBack) {
    namespace hd = sgcl::net::http::detail;
    auto ends = net::connection::in_memory();
    hd::Wire w(ends.first);
    const size_t block = config::io_buffer_size;
    ASSERT_EQ(w.capacity(), block);
    auto frame_front = [](uint32_t length, size_t total) {
        std::string b;
        h2::FrameWriter(b).header(length, h2::FrameType::data, 0, 1);
        b.resize(total, 'x');
        return b;
    };
    w.preload(frame_front(16384, block - 1));
    h2::room_for_frame(w);
    EXPECT_EQ(w.capacity(), block);   // not full: the next read has room
    w.preload("x");
    h2::room_for_frame(w);
    EXPECT_EQ(w.capacity(), h2::FrameHeaderSize + 16384);
    EXPECT_EQ(w.buffered(), block);
    h2::room_at_rest(w);
    EXPECT_EQ(w.capacity(), h2::FrameHeaderSize + 16384);   // bytes buffered: kept
    w.consume(w.buffered());
    h2::room_at_rest(w);
    EXPECT_EQ(w.capacity(), block);
    w.preload(frame_front(h2::LargestMaxFrameSize, block));
    h2::room_for_frame(w);
    EXPECT_EQ(w.capacity(), block + (size_t(64) << 10));
    w.consume(w.buffered());
    h2::room_at_rest(w);
    EXPECT_EQ(w.capacity(), block);
    hd::Wire tiny(ends.first);
    tiny.preload(std::string(5, 'x'));
    h2::room_for_frame(tiny);
    EXPECT_EQ(tiny.capacity(), block);
}

namespace {
    // Responses the server breaks off after their head (DESIGN 1230): a
    // handler that throws after a flush (chunked over HTTP/1.1; /sized with
    // a Content-Length of 11, whose unflushed "rest" would make it whole),
    // one that returns short of the content-length it set (/short), and a
    // handler held until the test lets it go (/held), a stream beside them;
    // over HTTP/2 also one past the content-length it set (/long) and, when
    // `unreadable` names a file, one whose file of the body cannot be read
    // after a flush (opened for writing only)
    std::atomic<bool> breaking_release{false};

    net::http::server breaking(const std::string& unreadable = std::string()) {
        net::http::server s;
        s.h2c = true;
        s.on_error = [](const sgcl::string&) {};   // the throws are the test's: no lines on stderr
        s.route("GET /hello", [](net::http::request r, net::http::response_writer w) {
            w.write("hello over " + r.proto() + "\n");
        });
        s.route("GET /chunked", [](net::http::request, net::http::response_writer w) -> async::task<> {
            w.write("partial");
            (void)co_await w.async_flush();
            w.write("rest");
            throw std::runtime_error("after the head");
        });
        s.route("GET /sized", [](net::http::request, net::http::response_writer w) -> async::task<> {
            w.set_header("Content-Length", "11");
            w.write("partial");
            (void)co_await w.async_flush();
            w.write("rest");
            throw std::runtime_error("after the head");
        });
        s.route("GET /short", [](net::http::request, net::http::response_writer w) -> async::task<> {
            w.set_header("Content-Length", "100");
            w.write("partial");
            (void)co_await w.async_flush();
        });
        s.route("GET /held", [](net::http::request, net::http::response_writer w) -> async::task<> {
            co_await held_by(breaking_release);
            w.write("held\n");
        });
        s.route("GET /long", [](net::http::request, net::http::response_writer w) -> async::task<> {
            w.set_header("Content-Length", "3");
            w.write("partial");
            (void)co_await w.async_flush();
        });
        if (!unreadable.empty()) {
            s.route("GET /unreadable", [unreadable](net::http::request, net::http::response_writer w) -> async::task<> {
                w.write("partial");
                (void)co_await w.async_flush();
                auto f = io::open(sgcl::string(unreadable), io::open_flags::write);
                if (f) {
                    (void)w.write(*f);   // its read fails: the writer's first error
                }
            });
        }
        return s;
    }

    // A raw client of HTTP/2 to `r`: by prior knowledge, or over TLS with
    // ALPN h2, its preface sent
    void open_raw(optional<RawClient>& c, const Running& r, bool secure) {
        if (!secure) {
            c.emplace(r.port);
            return;
        }
        net::tls::config tc;
        tc.server_name = "localhost";
        tc.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        tc.alpn = {sgcl::string("h2")};
        auto tls = net::tls::connect(sgcl::string("127.0.0.1:" + std::to_string(r.port)), tc);
        ASSERT_TRUE(tls) << std::string(tls.error().message().as_string_view());
        c.emplace(*tls);
        std::string first(h2::Preface, h2::PrefaceSize);
        h2::FrameWriter(first).settings(nullptr, 0);
        c->send(first);
    }

    // What a stream's frames end with: its DATA, and RST_STREAM (its code)
    // or END_STREAM; neither within 30 s (a net, not a measure): timed_out
    struct StreamEnd {
        std::string data;
        bool reset = false;
        uint32_t code = 0;
        bool end_stream = false;
        bool timed_out = false;
    };

    StreamEnd stream_end(RawClient& c, uint32_t id) {
        StreamEnd e;
        for (;;) {
            auto g = c.next([id](auto& g) {
                return g.stream == id && (g.type == h2::FrameType::data || g.type == h2::FrameType::headers || g.type == h2::FrameType::rst_stream);
            }, 30000ms);
            if (!g) {
                e.timed_out = true;
                return e;
            }
            if (g->type == h2::FrameType::rst_stream) {
                e.reset = true;
                e.code = g->code;
                return e;
            }
            if (g->type == h2::FrameType::data) {
                e.data += g->payload;
            }
            if (g->end) {
                e.end_stream = true;
                return e;
            }
        }
    }
}

// A response broken off after its head over HTTP/2 (DESIGN 1230): the stream
// is reset INTERNAL_ERROR (RFC 9113 §5.4.2, §7), never ended by END_STREAM:
// a handler that throws after a flush (what it wrote after the flush not
// sent), and one that ends short of the content-length it set, which ended
// with END_STREAM would be malformed (§8.1.1). Before, both streams ended
// with END_STREAM: the throw's as a whole body, /short's and /long's (DATA
// past its content-length) as malformed ones. A file of the body that cannot
// be read after a flush is the writer's error, whose stream was reset CANCEL
// before, and still is: not a body taken for whole. The connection and its
// other stream go on: /held, open across the resets, completes on the same
// connection; h2c and TLS
TEST(H2Server_Tests, AResponseBrokenOffAfterItsHeadIsReset) {
    sgcl_test::TempDir dir("sgcl_h2_ends");
    const std::string unreadable = (dir.path() / "body").string();
    std::ofstream(unreadable) << "never read";
    for (bool secure : {false, true}) {
        SCOPED_TRACE(secure ? "tls" : "h2c");
        breaking_release = false;
        Running r(breaking(unreadable), secure);
        Release let_go{breaking_release};
        optional<RawClient> c;
        open_raw(c, r, secure);
        ASSERT_TRUE(c);
        c->request(1, "GET", "/held", true);
        uint32_t id = 3;
        for (const char* path : {"/chunked", "/sized", "/short", "/long", "/unreadable"}) {
            SCOPED_TRACE(path);
            c->request(id, "GET", path, true);
            auto e = stream_end(*c, id);
            EXPECT_FALSE(e.timed_out);
            EXPECT_EQ(e.data, "partial");
            EXPECT_FALSE(e.end_stream);
            EXPECT_TRUE(e.reset);
            EXPECT_EQ(e.code, uint32_t(std::string_view(path) == "/unreadable" ? h2::ErrorCode::cancel : h2::ErrorCode::internal_error));
            id += 2;
        }
        breaking_release = true;
        auto held = stream_end(*c, 1);
        EXPECT_TRUE(held.end_stream);
        EXPECT_FALSE(held.reset);
        EXPECT_EQ(held.data, "held\n");
    }
}

// The library's client over HTTP/2 (h2c and TLS) and HTTP/1.1: the head of a
// response broken off comes (200), its body's read fails, with
// connection_reset for the stream's reset and unexpected_eof for HTTP/1.1's
// cut body; the next request is served
TEST(H2Server_Tests, TheClientFailsTheBodyOfAResponseBrokenOff) {
    for (int form = 0; form < 3; ++form) {
        const bool secure = form == 1;
        const bool h1 = form == 2;
        SCOPED_TRACE(h1 ? "HTTP/1.1" : secure ? "tls" : "h2c");
        Running r(breaking(), secure);
        net::http::client c;
        c.timeout = 30s;   // a net (RULES, tests under load), not a measure
        if (secure) {
            c.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
            c.tls.server_name = sgcl::string("localhost");
        } else {
            c.h2c = !h1;
        }
        const std::string base = (secure ? "https://127.0.0.1:" : "http://127.0.0.1:") + std::to_string(r.port);
        for (const char* path : {"/chunked", "/sized", "/short"}) {
            SCOPED_TRACE(path);
            auto res = c.get(sgcl::string(base + path));
            ASSERT_TRUE(res) << std::string(res.error().message().as_string_view());
            EXPECT_EQ(res->proto(), h1 ? "HTTP/1.1" : "HTTP/2.0");
            EXPECT_EQ(res->status(), 200);
            auto body = res->text();
            ASSERT_FALSE(body) << std::string(body->as_string_view());
            if (h1) {
                EXPECT_EQ(body.error().code(), io::errc::unexpected_eof) << std::string(body.error().message().as_string_view());
            } else {
                EXPECT_EQ(body.error().code(), std::errc::connection_reset) << std::string(body.error().message().as_string_view());
            }
        }
        auto next = c.get(sgcl::string(base + "/hello"));
        ASSERT_TRUE(next) << std::string(next.error().message().as_string_view());
        EXPECT_EQ(*next->text(), h1 ? "hello over HTTP/1.1\n" : "hello over HTTP/2.0\n");
    }
}

// curl, the oracle of what a client makes of a response broken off: its
// exit status for each form (18, CURLE_PARTIAL_FILE: a body short of its
// length or without its last chunk; 92, CURLE_HTTP2_STREAM: a stream reset),
// never 0 with the cut body taken for whole; to HTTP/1.0 the body ends with
// the connection, which curl, as any client, takes for the end (0)
TEST(H2Server_Tests, CurlFailsAResponseBrokenOff) {
    if (!test_helpers::have_tool("curl") || run("curl -V").find("HTTP2") == std::string::npos) {
        GTEST_SKIP() << "no curl with HTTP/2 on the PATH";
    }
    for (bool secure : {false, true}) {
        SCOPED_TRACE(secure ? "tls" : "plain");
        Running r(breaking(), secure);
        auto at = [&](const std::string& path) {   // the name localhost sent to 127.0.0.1 (DESIGN 1482)
            return secure ? "--cacert '" + testdata("ca.pem") + "'" + sgcl_test::curl_by_name("https", "localhost", r.port, path)
                          : "http://127.0.0.1:" + std::to_string(r.port) + path;
        };
        auto exit_of = [&](const std::string& form, const std::string& path) {
            return run("curl -s -o /dev/null --max-time 30 " + form + " " + at(path) + " > /dev/null 2>&1; echo $?");
        };
        const std::string h2 = secure ? "--http2" : "--http2-prior-knowledge";
        EXPECT_EQ(exit_of("--http1.1", "/chunked"), "18\n");
        EXPECT_EQ(exit_of("--http1.1", "/sized"), "18\n");
        EXPECT_EQ(exit_of("--http1.1", "/short"), "18\n");
        EXPECT_EQ(exit_of(h2, "/chunked"), "92\n");
        EXPECT_EQ(exit_of(h2, "/sized"), "92\n");
        EXPECT_EQ(exit_of(h2, "/short"), "92\n");
        EXPECT_EQ(exit_of("--http1.0", "/chunked"), "0\n");
        EXPECT_EQ(exit_of(h2, "/hello"), "0\n");
    }
}
