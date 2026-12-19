//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The WebSocket frames the library writes (RFC 6455 §5) read by an
// independent implementation: golang.org/x/net/websocket of the Go module
// cache (v0.61.0), run, never read, through a helper of the test's own
// (go_xnet_websocket/main.go) that reads and writes frame by frame below the
// package's message codecs, so each frame's header is seen as written. Both
// ways: the library's client against the package's server, and the
// package's client against the library's server. Text and binary messages
// at the lengths where the header's length changes form (0, 1, 125, 126,
// 65535, 65536: §5.2's 7-bit, 16-bit and 64-bit forms, each the shortest,
// §5.2 "the minimal number of bytes MUST be used"), each echoed and
// compared; the mask on every frame of a client and on none of a server
// (§5.1, §5.3); a ping and its pong both ways (§5.5.2, §5.5.3); the close
// codes both ways (§5.5.1, §7.4).
//
// Not covered by this oracle: fragmented messages. The library writes every
// message as one frame (websocket.h), and the package's frame writer sets
// FIN on every frame it writes, so neither side here can write a fragment;
// the library's reading of fragments stays with the hand-written Go peer
// of websocket.cpp (go_websocket). The helper runs under the time cap of
// tests/common/capped_run.h; the test skips, with the reason, where go or
// the module is absent.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/net/go_module.h>
#include <tests/net/helper_process.h>
#include <sgcl/net/http/http.h>

#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using ws = net::http::websocket;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    std::string str(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    span<const byte> bytes_of(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string hex(const std::string& s) {
        static const char* digits = "0123456789abcdef";
        std::string out;
        for (unsigned char c : s) {
            out += digits[c >> 4];
            out += digits[c & 15];
        }
        return out;
    }

    // The helper, built once per process; "" with the reason in why()
    std::string& why() {
        static std::string w;
        return w;
    }

    const std::string& helper() {
        static const std::string path = go_module::build("tests/net/http/go_xnet_websocket/main.go", "xnet_websocket", "\tgolang.org/x/net v0.61.0\n", &why());
        return path;
    }

    net::http::client direct() {
        net::http::client c;
        c.proxy = net::http::proxy();
        return c;
    }

    // The header's length a client's frame of n bytes has (§5.2): the
    // shortest length form, and the 4 bytes of the mask
    int client_header(size_t n) {
        return (n <= 125 ? 2 : n <= 65535 ? 4 : 10) + 4;
    }

    // A message of n bytes: letters for text, every byte value for binary
    std::string payload(bool binary, size_t n) {
        std::string s(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            s[i] = binary ? char(uint8_t(i * 7)) : char('a' + i % 26);
        }
        return s;
    }

    // What the library's server saw of the package's client
    struct Seen {
        std::mutex lock;
        std::vector<std::string> messages;
        std::string ended;
        int close_status = 0;
        std::string close_reason;
    };
}

// The library's client against the package's server: every frame the
// client writes read by the package, its header as the RFC wants it; the
// server's echoes, pings and close frames read by the client
TEST(WebSocketXnet_Tests, OurClientAgainstThePackagesServer) {
    if (helper().empty()) {
        GTEST_SKIP() << "golang.org/x/net/websocket not available: " << why();
    }
    // a server's lines read as they come; ended by the wrapper's group kill
    const go_module::cap_clock cap{"go_xnet_websocket", 120};
    test_helpers::helper_process p("'" + helper() + "' server", cap.seconds);
    ASSERT_TRUE(p);
    const int port = p.read_port();
    ASSERT_GT(port, 0) << cap.note();
    const std::string url = "ws://127.0.0.1:" + std::to_string(port) + "/echo";
    std::string line;
    {
        auto c = direct().websocket(sgcl::string(url));
        ASSERT_TRUE(c) << text(c.error().message());
        for (bool binary : {false, true}) {
            for (size_t n : {size_t(0), size_t(1), size_t(125), size_t(126), size_t(65535), size_t(65536)}) {
                const std::string m = payload(binary, n);
                ASSERT_TRUE(binary ? c->send(bytes_of(m)) : c->send(std::string_view(m)));
                auto back = c->receive();
                ASSERT_TRUE(back) << text(back.error().message());
                EXPECT_EQ(back->binary, binary) << n;
                EXPECT_TRUE(str(back->data) == m) << binary << " " << n;
                ASSERT_TRUE(p.read_line(line)) << cap.note();
                EXPECT_EQ(line, "frame " + std::to_string(binary ? 2 : 1) + " fin=true masked=true header=" + std::to_string(client_header(n)) + " len=" + std::to_string(n));
            }
        }
        // a ping of ours: the package reads it and answers; the pong is
        // read on the way to the next message
        ASSERT_TRUE(c->ping(bytes_of("sgcl-ping")));
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "frame 9 fin=true masked=true header=6 len=9");
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "ping " + hex("sgcl-ping"));
        ASSERT_TRUE(c->send(std::string_view("after the ping")));
        EXPECT_EQ(text(c->receive()->text()), "after the ping");
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "frame 1 fin=true masked=true header=6 len=14");
        // the package's ping: our receive answers it with a pong of its data
        // (§5.5.3), while it waits for the next message
        ASSERT_TRUE(c->send(std::string_view("ping-me go-ping")));
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "frame 1 fin=true masked=true header=6 len=15");
        tracked_ptr<std::string> got = make_tracked<std::string>();
        auto received = async::spawn([](ws c, tracked_ptr<std::string> got) -> async::task<> {
            auto m = co_await c.async_receive();
            *got = m ? text(m->text()) : "error: " + text(m.error().message());
        }(*c, got));
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "frame 10 fin=true masked=true header=6 len=7");
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "pong " + hex("go-ping"));
        ASSERT_TRUE(c->send(std::string_view("last")));
        received.wait();
        EXPECT_EQ(*got, "last");
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "frame 1 fin=true masked=true header=6 len=4");
        // our close: its code and reason as the package reads them, the
        // package's close frame back
        ASSERT_TRUE(c->close(4000, "sgcl done"));
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "frame 8 fin=true masked=true header=6 len=11");
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "close 4000 sgcl done");
        EXPECT_EQ(c->close_status(), 4000);
    }
    {
        // the package's close: its code and reason read by our receive,
        // and our close frame of answer read by the package (§5.5.1)
        auto c = direct().websocket(sgcl::string(url));
        ASSERT_TRUE(c) << text(c.error().message());
        ASSERT_TRUE(c->send(std::string_view("close-with 4001 bye")));
        auto m = c->receive();
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().code(), net::errc::websocket_closed);
        EXPECT_EQ(c->close_status(), 4001);
        EXPECT_EQ(text(c->close_reason()), "bye");
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line, "frame 1 fin=true masked=true header=6 len=19");
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line.rfind("frame 8 fin=true masked=true header=6 len=", 0), 0u) << line;
        ASSERT_TRUE(p.read_line(line)) << cap.note();
        EXPECT_EQ(line.rfind("close 4001", 0), 0u) << line;   // RFC 6455 §5.5.1: the code received, echoed
    }
    std::printf("[ websocket x/net server ] dropped queries: %d\n", cap.dropped());
    EXPECT_EQ(cap.dropped(), 0) << cap.note();
}

// The package's client against the library's server: every frame the
// server writes read by the package (no mask, the shortest length form),
// its pings and pongs, and its answer to the package's close
TEST(WebSocketXnet_Tests, ThePackagesClientAgainstOurServer) {
    if (helper().empty()) {
        GTEST_SKIP() << "golang.org/x/net/websocket not available: " << why();
    }
    net::http::server srv;
    tracked_ptr<Seen> seen = make_tracked<Seen>();
    srv.route("/echo", [seen](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto c = co_await ws::async_accept(req, w);
        if (!c) {
            std::lock_guard g(seen->lock);
            seen->ended = "accept: " + text(c.error().message());
            co_return;
        }
        for (;;) {
            auto m = co_await c->async_receive();
            if (!m) {
                std::lock_guard g(seen->lock);
                seen->ended = text(m.error().message());
                seen->close_status = c->close_status();
                seen->close_reason = text(c->close_reason());
                co_return;
            }
            const std::string got = str(m->data);
            {
                std::lock_guard g(seen->lock);
                seen->messages.push_back(got);
            }
            if (!m->binary && got.rfind("ping-me ", 0) == 0) {
                sgcl::vector<byte> data;
                for (size_t i = 8; i < got.size(); ++i) {
                    data.push_back(byte(got[i]));
                }
                if (!co_await c->async_ping(data)) {
                    co_return;
                }
                continue;
            }
            auto sent = m->binary ? co_await c->async_send(m->data.as_slice()) : co_await c->async_send(m->text());
            if (!sent) {
                co_return;
            }
        }
    });
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    auto r = sgcl_test::run_capped("'" + helper() + "' client ws://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/echo", 120, {.merge_err = true});
    srv.close();
    (void)serving.wait();
    std::printf("[ websocket x/net client ] dropped queries: %d\n", r.capped ? 1 : 0);
    ASSERT_FALSE(r.capped) << "a dropped query: go_xnet_websocket past its cap of 120 s";
    EXPECT_EQ(r.status, 0) << r.out;
    // 12 echoes, the pong, the ping, the close: each "ok"
    size_t oks = 0;
    for (size_t at = 0; (at = r.out.find("ok ", at)) != std::string::npos; ++at) {
        if (at == 0 || r.out[at - 1] == '\n') {
            ++oks;
        }
    }
    EXPECT_EQ(oks, 15u) << r.out;
    EXPECT_EQ(r.out.find("FAIL"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("\ndone\n"), std::string::npos) << r.out;
    std::lock_guard g(seen->lock);
    EXPECT_EQ(seen->close_status, 4002);
    EXPECT_EQ(seen->close_reason, "go done");
    EXPECT_EQ(seen->messages.size(), 13u);   // 12 echoed, "ping-me from-sgcl"
}
