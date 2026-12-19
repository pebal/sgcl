//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http::websocket (RFC 6455, permessage-deflate RFC 7692). The frame codec,
// the mask, UTF-8 as it comes, the close payload, the handshake's key (the
// RFC's example), the deflate parameters and RFC 7692's own examples; the
// client and the server of the module against each other (text, bytes,
// empty and large messages, limits, subprotocols, fields, compression,
// refusals, the close handshake, a stop, keep-alive); cases in the manner
// of Autobahn's written from the RFC, against the server and the client by
// a peer of raw frames (fragmentation, control frames among fragments,
// invalid UTF-8 failing fast, reserved bits and opcodes, control frames too
// long or fragmented, masks on the wrong side, every close code); wss://,
// through an HTTP proxy and SOCKS5; interop with a peer written by hand in
// Go from the RFC with the standard library alone (go_websocket/main.go),
// and with curl where its build has ws (skipped otherwise).
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/eventually.h>
#include <src/net/http/detail/websocket.h>
#include <src/net/http/websocket_state.h>   // read_pending: a receive waits (the keep-alive's rule)
#include <src/net/connection_state.h>         // socket_fd: the systems' buffers made small
#include <src/core/detail/collector.h>        // the weak phase's seam of a build with assertions (debug_weak_cell_hook)
#include <tests/net/helper_process.h>
#include <tests/source_root.h>
#include <tests/net/socks5_server.h>
#include <tests/net/http/proxy_server.h>
#include <sgcl/async/timeout.h>
#include <sgcl/core/detail/park.h>   // the test hook's wait, parked
#include <sgcl/net/http/http.h>
#include <sgcl/compress.h>
#include <tests/common/text_bytes.h>

#include <sys/socket.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;
using namespace sgcl::net::http::detail;
using sgcl_test::HttpProxyServer;
using sgcl_test::Socks5TestServer;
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

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    std::string frame(uint8_t b0, const std::string& payload, bool masked, uint32_t mask = 0x11223344u) {
        uint8_t h[14];
        size_t n = write_ws_header(h, true, false, WsOpcode::text, payload.size(), masked, mask);
        h[0] = b0;
        std::string out(reinterpret_cast<const char*>(h), n);
        std::string p = payload;
        if (masked) {
            ws_mask(reinterpret_cast<uint8_t*>(p.data()), p.size(), mask, 0);
        }
        return out + p;
    }

    std::string close_payload(uint16_t code, const std::string& reason = "") {
        return std::string{char(code >> 8), char(code & 0xFF)} + reason;
    }

    // A peer of raw frames over a connection: what it reads kept in buf
    struct Raw {
        net::connection c;
        std::string buf;
        bool masks = false;

        bool fill() {
            vector<byte> b(65536);
            auto n = c.read(b.as_slice());
            if (!n || *n == 0) {
                return false;
            }
            buf.append(reinterpret_cast<const char*>(b.data()), *n);
            return true;
        }

        // fill() with a real-time net (test_wait's): bytes that do not come
        // in time end the connection, so a read of what a peer never sends
        // (a ping of the old code) fails instead of hanging
        bool fill_in_time() {
            vector<byte> b(65536);
            auto t = async::spawn(c.async_read(b.as_slice()));
            if (!test_wait::eventually([&] { return t.done(); })) {
                (void)c.close();
                (void)t.wait();
                return false;
            }
            auto n = t.wait();
            if (!n || *n == 0) {
                return false;
            }
            buf.append(reinterpret_cast<const char*>(b.data()), *n);
            return true;
        }

        void send(const std::string& bytes) {
            (void)c.write(sgcl::string(bytes));
        }

        void send(uint8_t b0, const std::string& payload) {
            send(frame(b0, payload, masks));
        }

        // the next frame's first byte and payload; b0 0 at the end (and, with
        // in_time, when nothing comes within the net)
        std::pair<uint8_t, std::string> next(bool in_time = false) {
            for (;;) {
                WsFrame f;
                const char* why = "";
                auto st = parse_ws_frame(reinterpret_cast<const uint8_t*>(buf.data()), buf.size(), !masks, true, f, why);
                if (st == WsParse::frame && buf.size() >= f.header + f.length) {
                    uint8_t b0 = uint8_t(buf[0]);
                    std::string p = buf.substr(f.header, size_t(f.length));
                    if (f.masked) {
                        ws_mask(reinterpret_cast<uint8_t*>(p.data()), p.size(), f.mask, 0);
                    }
                    buf.erase(0, f.header + size_t(f.length));
                    return {b0, p};
                }
                if (st == WsParse::invalid || !(in_time ? fill_in_time() : fill())) {
                    return {0, std::string()};
                }
            }
        }

        // the close frame's code, 0 when the connection ended without one
        int close_code() {
            for (;;) {
                auto [b0, p] = next();
                if (b0 == 0) {
                    return 0;
                }
                if ((b0 & 0x0F) == 0x8) {
                    return p.size() >= 2 ? (uint8_t(p[0]) << 8) | uint8_t(p[1]) : 1005;
                }
            }
        }

        // whether the connection ends (after what it still sends)
        bool ends() {
            for (int i = 0; i < 100; ++i) {
                if (!fill()) {
                    return true;
                }
            }
            return false;
        }

        // the same with a real-time net for each read: false when nothing
        // comes within it (the connection then closed here)
        bool ends_in_time() {
            for (int i = 0; i < 100; ++i) {
                vector<byte> b(65536);
                auto t = async::spawn(c.async_read(b.as_slice()));
                if (!test_wait::eventually([&] { return t.done(); })) {
                    (void)c.close();
                    (void)t.wait();
                    return false;
                }
                auto n = t.wait();
                if (!n || *n == 0) {
                    return true;
                }
            }
            return false;
        }
    };

    // Whether a receive of `w` waits in a read of the connection: the
    // keep-alive judges only such a receive (DESIGN 1246), so a test moves
    // the clock past a ping only once it holds
    bool receiving(const ws& w) {
        return net::http::detail::WebSocketAccess::impl(w)->read_pending.load() != 0;
    }

    // Whether `w` has read a frame of the peer since its last ping was
    // started, that ping's marks stored (its write done): a test moves the
    // clock past the ping's look only once it holds, as the look judges
    // what the receive has read, not what has come
    bool heard_since_ping(const ws& w) {
        auto s = net::http::detail::WebSocketAccess::impl(w);
        return !s->ping_out.load() && s->last_heard.load() >= s->ping_from.load();
    }

    // What the server's handler saw: each message, and how it ended
    struct Seen {
        std::mutex lock;
        std::vector<std::string> messages;
        std::string ended;
        int close_status = 0;
        std::string close_reason;
        std::string subprotocol;
        bool compression = false;
        ws conn;                         // the handler's connection (PingServer), once taken
        std::atomic<bool> taken{false};

        void add(const std::string& m) {
            std::lock_guard g(lock);
            messages.push_back(m);
        }

        std::string end() {
            std::lock_guard g(lock);
            return ended;
        }
    };

    // An echo server of the module: each message back as it came; the
    // handler's view kept in seen
    struct EchoServer {
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<Seen> seen = make_tracked<Seen>();

        explicit EchoServer(const ws::options& o = ws::options(), const optional<net::tls::config>& tls = nullopt) {
            tracked_ptr<Seen> s = seen;
            tracked_ptr<ws::options> opts = make_tracked<ws::options>(o);
            srv.route("/ws", [s, opts](net::http::request req, net::http::response_writer w) -> async::task<> {
                auto c = co_await ws::async_accept(req, w, *opts);
                if (!c) {
                    std::lock_guard g(s->lock);
                    s->ended = "accept: " + text(c.error().message());
                    co_return;
                }
                {
                    std::lock_guard g(s->lock);
                    s->subprotocol = text(c->subprotocol());
                    s->compression = c->compression();
                }
                for (;;) {
                    auto m = co_await c->async_receive();
                    if (!m) {
                        std::lock_guard g(s->lock);
                        s->ended = text(m.error().message());
                        s->close_status = c->close_status();
                        s->close_reason = text(c->close_reason());
                        co_return;
                    }
                    s->add((m->binary ? "b:" : "t:") + str(m->data));
                    auto sent = m->binary ? co_await c->async_send(m->data.as_slice()) : co_await c->async_send(m->text());
                    if (!sent) {
                        co_return;
                    }
                }
            });
            listener = tls ? *net::tls::listen("127.0.0.1:0", *tls) : *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~EchoServer() {
            srv.close();
            (void)serving.wait();
        }

        uint16_t port() const {
            return listener.local_endpoint().port();
        }

        sgcl::string url(const char* scheme = "ws", const char* host = "127.0.0.1") const {
            return sgcl::string(std::string(scheme) + "://" + host + ":" + std::to_string(port()) + "/ws");
        }

        // a peer of raw frames, its handshake done (or the answer's head in buf)
        Raw raw(const std::string& extra = "", const std::string& path = "/ws", bool* upgraded = nullptr) {
            Raw r;
            r.c = *net::tcp::connect(listener.local_endpoint());
            r.masks = true;
            r.send("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port()) +
                   "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n" + extra +
                   "\r\n");
            while (r.buf.find("\r\n\r\n") == std::string::npos && r.fill()) {
            }
            auto end = r.buf.find("\r\n\r\n");
            bool ok = r.buf.rfind("HTTP/1.1 101", 0) == 0;
            if (upgraded) {
                *upgraded = ok;
            }
            if (ok && end != std::string::npos) {
                r.buf.erase(0, end + 4);
            }
            return r;
        }
    };

    net::http::client direct() {
        net::http::client c;
        c.proxy = net::http::proxy();
        return c;
    }

    // A server of raw frames for the client's cases: the client's handshake
    // answered as given, the connection then the test's
    struct RawServer {
        net::listener listener = *net::tcp::listen("127.0.0.1:0");

        sgcl::string url() const {
            return sgcl::string("ws://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/x");
        }

        // the client's request read and answered: 101 with the accept of
        // its key and `extra` fields (or `answer` whole when given)
        Raw accept(const std::string& extra = "", const std::string& answer = "", std::string* request = nullptr, const std::string& behind = "") {
            Raw r;
            // waited for at most a minute: a client that never connects (a
            // refused connect) fails the test instead of a wait without end
            // (fix-load-net); r then holds no connection
            auto got = async::with_timeout(listener.async_accept(), 60s).wait();
            if (!got || !*got) {
                ADD_FAILURE() << "no connection accepted within a minute";
                return r;
            }
            r.c = **got;
            while (r.buf.find("\r\n\r\n") == std::string::npos && r.fill()) {
            }
            auto end = r.buf.find("\r\n\r\n");
            std::string head = r.buf.substr(0, end + 4);
            r.buf.erase(0, end + 4);
            if (request) {
                *request = head;
            }
            auto k = head.find("Sec-WebSocket-Key: ");
            std::string key = head.substr(k + 19, head.find("\r\n", k) - k - 19);
            if (!answer.empty()) {
                r.send(answer);
            } else {
                r.send("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + text(ws_accept(key)) + "\r\n" + extra + "\r\n" + behind);
            }
            return r;
        }
    };

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    const std::string& go_peer() {
        static std::string path = [] {
            if (!have("go")) {
                return std::string();
            }
            return test_helpers::go_helper("tests/net/http/go_websocket/main.go", "sgcl_go_websocket");
        }();
        return path;
    }

    net::tls::config server_tls() {
        net::tls::config c;
        c.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        c.alpn = {sgcl::string("h2"), sgcl::string("http/1.1")};
        return c;
    }
}

// --- the codec ----------------------------------------------------------------

TEST(WebSocketCodec_Tests, HeadersBothWays) {
    for (uint64_t len : {0ull, 1ull, 125ull, 126ull, 65535ull, 65536ull, 1ull << 32, (1ull << 63) - 1}) {
        for (bool masked : {false, true}) {
            uint8_t h[14];
            size_t n = write_ws_header(h, true, false, WsOpcode::binary, len, masked, 0xA1B2C3D4u);
            EXPECT_EQ(n, size_t(len < 126 ? 2 : len <= 0xFFFF ? 4 : 10) + (masked ? 4 : 0)) << len;
            for (size_t cut = 0; cut < n; ++cut) {
                WsFrame f;
                const char* why = "";
                EXPECT_EQ(parse_ws_frame(h, cut, masked, false, f, why), WsParse::more) << len << " " << cut;
            }
            WsFrame f;
            const char* why = "";
            ASSERT_EQ(parse_ws_frame(h, n, masked, false, f, why), WsParse::frame) << why;
            EXPECT_TRUE(f.fin);
            EXPECT_EQ(f.opcode, WsOpcode::binary);
            EXPECT_EQ(f.length, len);
            EXPECT_EQ(f.header, n);
            EXPECT_EQ(f.masked, masked);
            if (masked) {
                EXPECT_EQ(f.mask, 0xA1B2C3D4u);
            }
        }
    }
    // RFC 6455 §5.7's examples
    const uint8_t hello[] = {0x81, 0x05, 0x48, 0x65, 0x6c, 0x6c, 0x6f};
    WsFrame f;
    const char* why = "";
    ASSERT_EQ(parse_ws_frame(hello, sizeof hello, false, false, f, why), WsParse::frame);
    EXPECT_EQ(f.length, 5u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(hello) + f.header, 5), "Hello");
    uint8_t masked[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
    ASSERT_EQ(parse_ws_frame(masked, sizeof masked, true, false, f, why), WsParse::frame);
    ws_mask(masked + f.header, 5, f.mask, 0);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(masked) + f.header, 5), "Hello");
    const uint8_t first[] = {0x01, 0x03, 0x48, 0x65, 0x6c}, last[] = {0x80, 0x02, 0x6c, 0x6f};
    ASSERT_EQ(parse_ws_frame(first, sizeof first, false, false, f, why), WsParse::frame);
    EXPECT_FALSE(f.fin);
    EXPECT_EQ(f.opcode, WsOpcode::text);
    ASSERT_EQ(parse_ws_frame(last, sizeof last, false, false, f, why), WsParse::frame);
    EXPECT_TRUE(f.fin);
    EXPECT_EQ(f.opcode, WsOpcode::continuation);
    const uint8_t big[] = {0x82, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00};
    ASSERT_EQ(parse_ws_frame(big, sizeof big, false, false, f, why), WsParse::frame);
    EXPECT_EQ(f.length, 65536u);
}

TEST(WebSocketCodec_Tests, FramesThatBreakTheRules) {
    auto invalid = [](std::vector<uint8_t> b, bool expect_mask, bool deflate = false) {
        WsFrame f;
        const char* why = "";
        return parse_ws_frame(b.data(), b.size(), expect_mask, deflate, f, why) == WsParse::invalid;
    };
    EXPECT_TRUE(invalid({0xC1, 0x00}, false));          // RSV1 without the extension
    EXPECT_FALSE(invalid({0xC1, 0x00}, false, true));   // with it
    EXPECT_TRUE(invalid({0xA1, 0x00}, false, true));    // RSV2
    EXPECT_TRUE(invalid({0x91, 0x00}, false, true));    // RSV3
    for (uint8_t op : {3, 4, 5, 6, 7, 0xB, 0xC, 0xD, 0xE, 0xF}) {
        EXPECT_TRUE(invalid({uint8_t(0x80 | op), 0x00}, false)) << int(op);
    }
    EXPECT_TRUE(invalid({0x09, 0x00}, false));          // a ping fragmented
    EXPECT_TRUE(invalid({0x89, 0x7E, 0x00, 0x7E}, false));   // a ping of 126 bytes
    EXPECT_FALSE(invalid({0x89, 0x7D}, false));         // of 125
    EXPECT_TRUE(invalid({0xC9, 0x00}, false, true));    // a ping compressed
    EXPECT_TRUE(invalid({0x81, 0x00}, true));           // a client's frame unmasked
    EXPECT_TRUE(invalid({0x81, 0x80, 1, 2, 3, 4}, false));   // a server's frame masked
    EXPECT_TRUE(invalid({0x82, 0x7F, 0x80, 0, 0, 0, 0, 0, 0, 0}, false));   // the length's top bit
}

TEST(WebSocketCodec_Tests, TheMaskAtEveryOffsetAndAlignment) {
    std::string data(1000, '\0');
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = char(i * 7 + 3);
    }
    const uint32_t mask = 0xDEADBEEFu;
    const uint8_t key[4] = {0xEF, 0xBE, 0xAD, 0xDE};
    for (size_t start : {0, 1, 2, 3, 5, 8, 13}) {
        for (uint64_t offset : {0, 1, 2, 3, 6}) {
            std::string a = data;
            ws_mask(reinterpret_cast<uint8_t*>(a.data()) + start, a.size() - start, mask, offset);
            for (size_t i = start; i < a.size(); ++i) {
                ASSERT_EQ(uint8_t(a[i]), uint8_t(data[i] ^ key[(i - start + offset) % 4])) << start << " " << offset << " " << i;
            }
            ws_mask(reinterpret_cast<uint8_t*>(a.data()) + start, a.size() - start, mask, offset);
            EXPECT_EQ(a, data);
        }
    }
}

// The mask as a counted loop of words (vector code): every length to 80
// (the words, the tail, the vector blocks), every offset of the key
TEST(WebSocketCodec_Tests, TheMaskAtEveryLength) {
    const uint32_t mask = 0x9C3A5E71u;
    const uint8_t key[4] = {0x71, 0x5E, 0x3A, 0x9C};
    for (size_t n = 0; n <= 80; ++n) {
        for (uint64_t offset = 0; offset < 4; ++offset) {
            std::string data(n + 1, '\0');
            for (size_t i = 0; i < data.size(); ++i) {
                data[i] = char(i * 13 + n);
            }
            std::string a = data;
            ws_mask(reinterpret_cast<uint8_t*>(a.data()) + 1, n, mask, offset);
            ASSERT_EQ(a[0], data[0]);
            for (size_t i = 0; i < n; ++i) {
                ASSERT_EQ(uint8_t(a[1 + i]), uint8_t(data[1 + i] ^ key[(i + offset) % 4])) << n << " " << offset << " " << i;
            }
        }
    }
}

TEST(WebSocketCodec_Tests, TheMaskedCopyAtEveryLengthAndAlignment) {
    // a client's send masks into its room in one pass: the same bytes as a copy then ws_mask
    std::string data(300, '\0');
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = char(i * 11 + 5);
    }
    const uint32_t mask = 0xDEADBEEFu;
    const uint8_t key[4] = {0xEF, 0xBE, 0xAD, 0xDE};   // the header's order: mask's bytes from the low one
    for (size_t from : {0, 1, 3, 7}) {
        for (size_t to : {0, 1, 2, 5}) {
            for (size_t n : {size_t(0), size_t(1), size_t(3), size_t(4), size_t(7), size_t(8), size_t(9), size_t(15), size_t(16), size_t(17), size_t(31), size_t(64), size_t(255)}) {
                std::string out(n + to, '\x77');
                ws_mask_copy(reinterpret_cast<uint8_t*>(out.data()) + to, reinterpret_cast<const uint8_t*>(data.data()) + from, n, mask);
                for (size_t i = 0; i < to; ++i) {
                    ASSERT_EQ(out[i], '\x77');
                }
                for (size_t i = 0; i < n; ++i) {
                    ASSERT_EQ(uint8_t(out[to + i]), uint8_t(data[from + i] ^ key[i % 4])) << from << " " << to << " " << n << " " << i;
                }
            }
        }
    }
}

TEST(WebSocketCodec_Tests, Utf8AsItComes) {
    const std::vector<std::string> valid = {"", "plain", "\xC2\xA9", "\xE2\x82\xAC", "\xF0\x9F\x98\x80", "\xED\x9F\xBF", "\xEE\x80\x80", "\xF4\x8F\xBF\xBF",
                                            "\xE0\xA0\x80", "\xF0\x90\x80\x80", "\xCE\xBA\xE1\xBD\xB9\xCF\x83\xCE\xBC\xCE\xB5"};
    const std::vector<std::string> invalid = {"\x80", "\xBF", "\xC0\x80", "\xC1\xBF", "\xE0\x80\x80", "\xE0\x9F\xBF", "\xED\xA0\x80", "\xED\xBF\xBF",
                                              "\xF0\x80\x80\x80", "\xF0\x8F\xBF\xBF", "\xF4\x90\x80\x80", "\xF5\x80\x80\x80", "\xFF", "\xFE",
                                              "\xC2\x41", "\xE2\x82\x41", "a\xF0\x9F\x98"};
    for (auto& v : valid) {
        EXPECT_TRUE(valid_utf8(reinterpret_cast<const uint8_t*>(v.data()), v.size())) << v;
        for (size_t cut = 0; cut <= v.size(); ++cut) {   // in two pieces, cut anywhere
            Utf8Check c;
            EXPECT_TRUE(c.feed(reinterpret_cast<const uint8_t*>(v.data()), cut) && c.feed(reinterpret_cast<const uint8_t*>(v.data()) + cut, v.size() - cut) && c.complete());
        }
    }
    for (auto& v : invalid) {
        EXPECT_FALSE(valid_utf8(reinterpret_cast<const uint8_t*>(v.data()), v.size())) << v;
    }
    // an open sequence at a fragment's end is no failure yet; at the message's end it is
    Utf8Check c;
    EXPECT_TRUE(c.feed(reinterpret_cast<const uint8_t*>("\xE2\x82"), 2));
    EXPECT_FALSE(c.complete());
    // the failure as soon as the byte comes, before the rest
    Utf8Check d;
    EXPECT_FALSE(d.feed(reinterpret_cast<const uint8_t*>("\xCE\xBA\xE1\xBD\xB9\xCF\x83\xCE\xBC\xCE\xB5\xED\xA0\x80"), 14));
    std::string long_ascii(1000, 'a');
    long_ascii[777] = char(0xFF);
    EXPECT_FALSE(valid_utf8(reinterpret_cast<const uint8_t*>(long_ascii.data()), long_ascii.size()));
}

TEST(WebSocketCodec_Tests, ClosePayloads) {
    uint16_t code = 0;
    std::string reason;
    EXPECT_TRUE(parse_ws_close(nullptr, 0, code, reason));
    EXPECT_EQ(code, 1005);
    auto ok = [&](const std::string& p) { return parse_ws_close(reinterpret_cast<const uint8_t*>(p.data()), p.size(), code, reason); };
    EXPECT_FALSE(ok(std::string(1, '\x03')));
    for (int c : {1000, 1001, 1002, 1003, 1007, 1008, 1009, 1010, 1011, 1012, 1013, 1014, 3000, 3999, 4000, 4999}) {
        EXPECT_TRUE(ok(close_payload(uint16_t(c), "why"))) << c;
        EXPECT_EQ(code, c);
        EXPECT_EQ(reason, "why");
    }
    for (int c : {0, 999, 1004, 1005, 1006, 1015, 1016, 1100, 2000, 2999, 5000, 65535}) {
        EXPECT_FALSE(ok(close_payload(uint16_t(c)))) << c;
    }
    EXPECT_FALSE(ok(close_payload(1000, "\xFF")));
}

TEST(WebSocketCodec_Tests, TheHandshakesKeyAndChecks) {
    EXPECT_EQ(text(ws_accept("dGhlIHNhbXBsZSBub25jZQ==")), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");   // RFC 6455 §1.3
    auto k1 = ws_key(), k2 = ws_key();
    EXPECT_EQ(k1.size(), 24u);
    EXPECT_NE(k1, k2);
    auto answer = [](std::vector<std::pair<const char*, const char*>> fields, int status = 101, std::vector<std::string> offered = {}, bool deflate = false) {
        net::http::headers h;
        for (auto& f : fields) {
            h.add(f.first, f.second);
        }
        WsAnswer a;
        const char* why = check_ws_answer(status, h, "dGhlIHNhbXBsZSBub25jZQ==", offered, deflate, a);
        return why ? std::string(why) : "ok " + text(a.subprotocol) + (a.deflate ? " deflate" : "");
    };
    const std::pair<const char*, const char*> up{"Upgrade", "websocket"}, conn{"Connection", "Upgrade"}, acc{"Sec-WebSocket-Accept", "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="};
    EXPECT_EQ(answer({up, conn, acc}), "ok ");
    EXPECT_EQ(answer({{"upgrade", "WebSocket"}, {"connection", "keep-alive, upgrade"}, acc}), "ok ");
    EXPECT_EQ(answer({up, conn, acc}, 200), "the status is not 101");
    EXPECT_EQ(answer({conn, acc}), "no Upgrade: websocket");
    EXPECT_EQ(answer({up, acc}), "no Connection: upgrade");
    EXPECT_EQ(answer({up, conn, {"Sec-WebSocket-Accept", "wrong"}}), "a Sec-WebSocket-Accept not of the key");
    EXPECT_EQ(answer({up, conn, acc, {"Sec-WebSocket-Protocol", "chat"}}, 101, {"chat", "other"}), "ok chat");
    EXPECT_EQ(answer({up, conn, acc, {"Sec-WebSocket-Protocol", "chat"}}), "a subprotocol not offered");
    EXPECT_EQ(answer({up, conn, acc, {"Sec-WebSocket-Protocol", "a, b"}}, 101, {"a", "b"}), "more than one subprotocol");
    EXPECT_EQ(answer({up, conn, acc, {"Sec-WebSocket-Extensions", "permessage-deflate"}}), "an extension not offered");
    EXPECT_EQ(answer({up, conn, acc, {"Sec-WebSocket-Extensions", "permessage-deflate; server_no_context_takeover"}}, 101, {}, true), "ok  deflate");
    EXPECT_EQ(answer({up, conn, acc, {"Sec-WebSocket-Extensions", "permessage-deflate; client_max_window_bits=10"}}, 101, {}, true),
              "client_max_window_bits below 15");
    EXPECT_EQ(answer({up, conn, acc, {"Sec-WebSocket-Extensions", "x-other"}}, 101, {}, true), "an extension not offered");

    auto request = [](std::vector<std::pair<const char*, const char*>> fields, const char* method = "GET", int minor = 1) {
        net::http::headers h;
        for (auto& f : fields) {
            h.add(f.first, f.second);
        }
        const char* why = "";
        return check_ws_request(method, minor, h, why);
    };
    const std::pair<const char*, const char*> key{"Sec-WebSocket-Key", "dGhlIHNhbXBsZSBub25jZQ=="}, ver{"Sec-WebSocket-Version", "13"};
    EXPECT_EQ(request({up, conn, key, ver}), 0);
    EXPECT_EQ(request({up, conn, key, ver}, "POST"), 405);
    EXPECT_EQ(request({up, conn, key, ver}, "GET", 0), 400);
    EXPECT_EQ(request({conn, key, ver}), 400);
    EXPECT_EQ(request({up, key, ver}), 400);
    EXPECT_EQ(request({up, conn, key}), 426);
    EXPECT_EQ(request({up, conn, key, {"Sec-WebSocket-Version", "8"}}), 426);
    EXPECT_EQ(request({up, conn, ver}), 400);
    EXPECT_EQ(request({up, conn, ver, {"Sec-WebSocket-Key", "c2hvcnQ="}}), 400);   // 5 bytes
    EXPECT_EQ(request({up, conn, ver, {"Sec-WebSocket-Key", "not base64!"}}), 400);

    auto origin = [](const char* o, std::vector<std::string> allowed = {}) {
        net::http::headers h;
        h.add("Host", "example.com:8080");
        if (o) {
            h.add("Origin", o);
        }
        return ws_origin_allowed(h, allowed);
    };
    EXPECT_TRUE(origin(nullptr));
    EXPECT_TRUE(origin("http://example.com:8080"));
    EXPECT_FALSE(origin("http://evil.example"));
    EXPECT_TRUE(origin("http://app.example", {"app.example"}));
    EXPECT_TRUE(origin("https://anything", {"*"}));
}

TEST(WebSocketCodec_Tests, DeflateParameters) {
    WsDeflateParams p;
    EXPECT_TRUE(parse_ws_deflate("permessage-deflate", p));
    EXPECT_FALSE(p.server_no_context_takeover || p.client_no_context_takeover);
    EXPECT_TRUE(parse_ws_deflate("permessage-deflate; server_no_context_takeover; client_no_context_takeover", p));
    EXPECT_TRUE(p.server_no_context_takeover && p.client_no_context_takeover);
    EXPECT_TRUE(parse_ws_deflate("permessage-deflate; client_max_window_bits", p));
    EXPECT_EQ(p.client_max_window_bits, 0);
    EXPECT_TRUE(parse_ws_deflate("permessage-deflate; server_max_window_bits=10; client_max_window_bits=\"12\"", p));
    EXPECT_EQ(p.server_max_window_bits, 10);
    EXPECT_EQ(p.client_max_window_bits, 12);
    EXPECT_FALSE(parse_ws_deflate("permessage-deflate; server_max_window_bits", p));    // a value it must have
    EXPECT_FALSE(parse_ws_deflate("permessage-deflate; server_max_window_bits=7", p));
    EXPECT_FALSE(parse_ws_deflate("permessage-deflate; server_max_window_bits=16", p));
    EXPECT_FALSE(parse_ws_deflate("permessage-deflate; server_max_window_bits=09", p));
    EXPECT_FALSE(parse_ws_deflate("permessage-deflate; x=1", p));
    EXPECT_FALSE(parse_ws_deflate("permessage-deflate; server_no_context_takeover; server_no_context_takeover", p));
    EXPECT_FALSE(parse_ws_deflate("permessage-deflate; server_no_context_takeover=1", p));
    EXPECT_FALSE(parse_ws_deflate("x-webkit-deflate-frame", p));
    // the server's choice: the first it can take
    auto chosen = choose_ws_deflate({"permessage-deflate; server_max_window_bits=10", "permessage-deflate; client_no_context_takeover"});
    ASSERT_TRUE(chosen);
    EXPECT_TRUE(chosen->client_no_context_takeover);
    EXPECT_EQ(ws_deflate_answer(*chosen), "permessage-deflate; client_no_context_takeover");
    EXPECT_FALSE(choose_ws_deflate({"permessage-deflate; server_max_window_bits=9"}));
    EXPECT_TRUE(choose_ws_deflate({"permessage-deflate; server_max_window_bits=15"}));
}

TEST(WebSocketCodec_Tests, Rfc7692Examples) {
    auto inflate = [](WsDeflate& d, std::vector<uint8_t> in) {
        vector<byte> out;
        bool too_large = false;
        bool ok = d.decompress(in.data(), in.size(), out, 1 << 20, too_large);
        return ok ? str(out) : std::string("<failed>");
    };
    WsDeflate d(false, false);
    EXPECT_EQ(inflate(d, {0xf2, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00}), "Hello");   // §7.2.3.1
    EXPECT_EQ(inflate(d, {0xf2, 0x00, 0x11, 0x00, 0x00}), "Hello");               // §7.2.3.2: the window shared
    WsDeflate stored(false, false);
    EXPECT_EQ(inflate(stored, {0x00, 0x05, 0x00, 0xfa, 0xff, 0x48, 0x65, 0x6c, 0x6c, 0x6f, 0x00}), "Hello");   // §7.2.3.3
    WsDeflate final_block(false, false);
    EXPECT_EQ(inflate(final_block, {0xf3, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00, 0x00}), "Hello");   // §7.2.3.4: BFINAL set
    EXPECT_EQ(inflate(final_block, {0xf2, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00}), "Hello");         // and a message after it
    WsDeflate corrupt(false, false);
    EXPECT_EQ(inflate(corrupt, {0xff, 0xff, 0xff}), "<failed>");
    // the module's own both ways, the window kept and not
    for (bool reset : {false, true}) {
        WsDeflate out(reset, false), in(false, reset);
        std::string msg = "a message that repeats, a message that repeats, a message that repeats";
        std::vector<uint8_t> c1, c2;
        out.compress(reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), c1);
        out.compress(reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), c2);
        if (!reset) {
            EXPECT_LT(c2.size(), c1.size());   // the second refers to the first
        } else {
            EXPECT_EQ(c2, c1);
        }
        EXPECT_EQ(inflate(in, c1), msg);
        EXPECT_EQ(inflate(in, c2), msg);
        std::vector<uint8_t> empty;
        out.compress(nullptr, 0, empty);
        EXPECT_EQ(inflate(in, empty), "");
    }
    // flate::compress's whole stream (a last block) read as a message
    vector<byte> whole = compress::flate::compress("whole stream");
    WsDeflate any(false, false);
    EXPECT_EQ(inflate(any, std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(whole.data()), reinterpret_cast<const uint8_t*>(whole.data()) + whole.size())),
              "whole stream");
    // the limit on what it decompresses to
    WsDeflate big_out(false, false), big_in(false, false);
    std::string zeros(100000, '0');
    std::vector<uint8_t> c;
    big_out.compress(reinterpret_cast<const uint8_t*>(zeros.data()), zeros.size(), c);
    vector<byte> out;
    bool too_large = false;
    EXPECT_FALSE(big_in.decompress(c.data(), c.size(), out, 50000, too_large));
    EXPECT_TRUE(too_large);
}

// A direction's state is made at its first message (none at the handshake);
// one whose context is not kept is borrowed for the message from the shared
// pool and given back reset: two connections taking turns with it each read
// their own messages, a corrupt message or one past the limit leaves no
// state behind that the next borrower would see, and an empty pool makes one
TEST(WebSocketCodec_Tests, DeflateStatesAreLazyAndBorrowed) {
    auto inflate = [](WsDeflate& d, const std::vector<uint8_t>& in, size_t limit = 1 << 20) {
        vector<byte> out;
        bool too_large = false;
        bool ok = d.decompress(in.data(), in.size(), out, limit, too_large);
        return ok ? str(out) : std::string(too_large ? "<too large>" : "<failed>");
    };
    WsDeflate kept(false, false);
    EXPECT_FALSE(kept.holds_deflater());
    EXPECT_FALSE(kept.holds_inflater());
    std::vector<uint8_t> c;
    const std::string hello = "hello, hello, hello";
    kept.compress(reinterpret_cast<const uint8_t*>(hello.data()), hello.size(), c);
    EXPECT_TRUE(kept.holds_deflater());
    EXPECT_FALSE(kept.holds_inflater());
    EXPECT_EQ(inflate(kept, c), hello);
    EXPECT_TRUE(kept.holds_inflater());

    WsDeflate a_out(true, true), b_out(true, true), a_in(true, true), b_in(true, true);
    for (int i = 0; i < 4; ++i) {
        const std::string ma = "connection a, message " + std::to_string(i) + ", connection a";
        const std::string mb = std::string(200 + i, char('b' + i));
        std::vector<uint8_t> ca, cb;
        a_out.compress(reinterpret_cast<const uint8_t*>(ma.data()), ma.size(), ca);
        b_out.compress(reinterpret_cast<const uint8_t*>(mb.data()), mb.size(), cb);
        EXPECT_EQ(inflate(b_in, cb), mb);
        EXPECT_EQ(inflate(a_in, ca), ma);
        EXPECT_FALSE(a_out.holds_deflater() || b_out.holds_deflater() || a_in.holds_inflater() || b_in.holds_inflater());
    }
    // a corrupt message and one past the limit give the state back reset
    WsDeflate bad(true, true);
    EXPECT_EQ(inflate(bad, {0xff, 0xff, 0xff}), "<failed>");
    std::vector<uint8_t> zeros_c;
    const std::string zeros(100000, '0');
    a_out.compress(reinterpret_cast<const uint8_t*>(zeros.data()), zeros.size(), zeros_c);
    EXPECT_EQ(inflate(bad, zeros_c, 1000), "<too large>");
    const std::string after = "after the failures";
    std::vector<uint8_t> ca;
    a_out.compress(reinterpret_cast<const uint8_t*>(after.data()), after.size(), ca);
    EXPECT_EQ(inflate(bad, ca), after);
    EXPECT_EQ(inflate(a_in, ca), after);
    // the pool may be empty or hold one per thread: taken past it, new states are made
    auto d1 = ws_take_deflater();
    auto d2 = ws_take_deflater();
    auto i1 = ws_take_inflater();
    auto i2 = ws_take_inflater();
    EXPECT_TRUE(d1 && d2 && i1 && i2);
    EXPECT_NE(d1.get(), d2.get());
    EXPECT_NE(i1.get(), i2.get());
    ws_give_deflater(std::move(d1));
    ws_give_deflater(std::move(d2));
    ws_give_inflater(std::move(i1));
    ws_give_inflater(std::move(i2));
}

// --- the module's client and server -------------------------------------------

TEST(WebSocket_Tests, EchoOfTextAndBytes) {
    EchoServer server;
    auto c = direct().websocket(server.url());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->send("hello"));
    auto m = c->receive();
    ASSERT_TRUE(m) << text(m.error().message());
    EXPECT_FALSE(m->binary);
    EXPECT_EQ(text(m->text()), "hello");
    std::string bin = std::string("\0\1\2\xFF", 4);
    ASSERT_TRUE(c->send(bytes_of(bin)));
    m = c->receive();
    EXPECT_TRUE(m->binary);
    EXPECT_EQ(str(m->data), bin);
    ASSERT_TRUE(c->send(""));   // empty
    EXPECT_EQ(text(c->receive()->text()), "");
    ASSERT_TRUE(c->send(slice<const byte>()));
    m = c->receive();
    EXPECT_TRUE(m->binary && m->data.empty());
    for (size_t n : {125, 126, 127, 65535, 65536, 65537, 5000000}) {   // every length encoding, a large one
        std::string s(n, 'x');
        for (size_t i = 0; i < n; i += 997) {
            s[i] = char('a' + i % 26);
        }
        ASSERT_TRUE(c->send(sgcl::string(s)));
        auto r = c->receive();
        ASSERT_TRUE(r) << n;
        EXPECT_EQ(str(r->data), s) << n;
    }
    EXPECT_EQ(text(c->subprotocol()), "");
    EXPECT_FALSE(c->compression());
    EXPECT_FALSE(c->is_closed());
    EXPECT_EQ(c->close_status(), 0);
    ws copy = *c;   // the same connection
    EXPECT_TRUE(copy == *c);
    ASSERT_TRUE(c->close());
    EXPECT_TRUE(c->is_closed());
    EXPECT_EQ(c->close_status(), 1000);   // the server's echo
    auto after = c->send("late");
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), io::errc::closed);
    ASSERT_FALSE(c->receive());
    EXPECT_TRUE(c->close());   // twice: nothing more
    (void)test_wait::eventually([&] { return !server.seen->end().empty(); });   // 30 s a net, not a measure
    EXPECT_EQ(server.seen->end(), "websocket 1000: WebSocket closed by the peer");
    ws none;
    EXPECT_FALSE(none);
}

// A text of char is a message of text whatever form it comes in, a string, a
// literal, a text slice (a piece of a string, a slice of a std::string) or a
// std::string; bytes go as a message of bytes only as a slice<const byte>
// (DESIGN 642: a text slice went as bytes before the package widened
// detail::TextArgument, the coordinator's decision keeps it text)
TEST(WebSocket_Tests, ACharSliceIsTextAByteSliceIsBinary) {
    EchoServer server;
    auto c = direct().websocket(server.url());
    ASSERT_TRUE(c) << text(c.error().message());
    sgcl::string line("key=value");
    std::string std_text("from std");
    auto expect = [&](bool binary, const char* want) {
        auto m = c->receive();
        ASSERT_TRUE(m) << text(m.error().message());
        EXPECT_EQ(m->binary, binary) << want;
        EXPECT_EQ(str(m->data), want);
    };
    ASSERT_TRUE(c->send(line.as_slice(4)));
    expect(false, "value");
    ASSERT_TRUE(c->send(line.trim_prefix("key=")));
    expect(false, "value");
    ASSERT_TRUE(c->send(std_text));
    expect(false, "from std");
    ASSERT_TRUE(c->send(slice<const byte>(line.as_slice(4))));
    expect(true, "value");
    ASSERT_TRUE(c->send(text_bytes(std_text)));
    expect(true, "from std");
    ASSERT_TRUE(async::spawn(c->async_send(line.as_slice(0, 3))).wait());
    expect(false, "key");
    ASSERT_TRUE(async::spawn(c->async_send(slice<const byte>(line.as_slice(0, 3)))).wait());
    expect(true, "key");
    ASSERT_TRUE(c->close());
}

TEST(WebSocket_Tests, CloseCodesAndReasons) {
    EchoServer server;
    auto c = direct().websocket(server.url());
    ASSERT_TRUE(c);
    EXPECT_EQ(c->close(999, "x").error().code(), std::errc::invalid_argument);
    EXPECT_EQ(c->close(1005, "x").error().code(), std::errc::invalid_argument);
    EXPECT_EQ(c->close(4000, sgcl::string(std::string(124, 'r'))).error().code(), std::errc::invalid_argument);
    EXPECT_EQ(c->close(4000, sgcl::string(std::string("\xFF"))).error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(c->is_closed());   // nothing sent for those
    ASSERT_TRUE(c->close(4000, sgcl::string(std::string(123, 'r'))));
    (void)test_wait::eventually([&] { return !server.seen->end().empty(); });   // 30 s a net, not a measure
    std::lock_guard g(server.seen->lock);
    EXPECT_EQ(server.seen->close_status, 4000);
    EXPECT_EQ(server.seen->close_reason, std::string(123, 'r'));
}

TEST(WebSocket_Tests, SubprotocolsFieldsAndRefusals) {
    ws::options so;
    so.subprotocols = {sgcl::string("v2"), sgcl::string("v1")};
    so.headers.set("X-Server", "yes");
    so.origins = {sgcl::string("app.example")};
    EchoServer server(so);
    ws::options co;
    co.subprotocols = {sgcl::string("v1"), sgcl::string("v2")};
    co.headers.set("X-Client", "1");
    auto c = direct().websocket(server.url(), co);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(text(c->subprotocol()), "v2");   // the server's preference
    EXPECT_TRUE(c->send("x"));
    EXPECT_TRUE(c->receive());
    {
        std::lock_guard g(server.seen->lock);
        EXPECT_EQ(server.seen->subprotocol, "v2");
    }
    (void)c->close();

    // none in common: none chosen
    ws::options other;
    other.subprotocols = {sgcl::string("v9")};
    auto none = direct().websocket(server.url(), other);
    ASSERT_TRUE(none);
    EXPECT_EQ(text(none->subprotocol()), "");
    (void)none->close();

    // origins: its own host, one allowed, one not
    ws::options from;
    from.headers.set("Origin", "https://app.example");
    EXPECT_TRUE(direct().websocket(server.url(), from));
    from.headers.set("Origin", sgcl::string("http://127.0.0.1:" + std::to_string(server.port())));
    EXPECT_TRUE(direct().websocket(server.url(), from));
    from.headers.set("Origin", "https://evil.example");
    auto refused = direct().websocket(server.url(), from);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::websocket_handshake);
    EXPECT_NE(text(refused.error().message()).find("403"), std::string::npos) << text(refused.error().message());

    // requests that are not an upgrade, refused by the server
    auto plain = direct().get(server.url("http"));
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->status(), 400);
    (void)plain->text();
    net::http::request v8("GET", server.url("http"));
    v8.set_header("Upgrade", "websocket").set_header("Connection", "Upgrade").set_header("Sec-WebSocket-Key", "dGhlIHNhbXBsZSBub25jZQ==").set_header("Sec-WebSocket-Version", "8");
    auto old = direct().send(v8);
    ASSERT_TRUE(old);
    EXPECT_EQ(old->status(), 426);
    EXPECT_EQ(old->header("Sec-WebSocket-Version"), "13");
    (void)old->text();
    auto post = direct().post(server.url("http"), "text/plain", "x");
    EXPECT_EQ(post->status(), 405);
    (void)post->text();
}

TEST(WebSocket_Tests, AnHttp2RequestIsRefused) {
    net::http::server srv;
    srv.h2c = true;
    tracked_ptr<std::string> got = make_tracked<std::string>();
    srv.route("/ws", [got](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto c = co_await ws::async_accept(req, w);
        *got = c ? "accepted" : text(c.error().message());
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::http::client h2 = direct();
    h2.h2c = true;
    auto res = h2.get(sgcl::string("http://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/ws"));
    ASSERT_TRUE(res);
    EXPECT_EQ(text(res->proto()), "HTTP/2.0");
    EXPECT_EQ(res->status(), 505);
    (void)res->text();
    EXPECT_EQ(*got, "websocket an HTTP/2 request (RFC 8441 is not served): WebSocket handshake failed");
    srv.close();
    (void)serving.wait();
}

TEST(WebSocket_Tests, Compression) {
    ws::options so;
    so.compression = true;
    EchoServer server(so);
    ws::options co;
    co.compression = true;
    auto c = direct().websocket(server.url(), co);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_TRUE(c->compression());
    std::string repeated;
    for (int i = 0; i < 2000; ++i) {
        repeated += "compress me " + std::to_string(i % 10) + " ";
    }
    for (int i = 0; i < 5; ++i) {   // the window kept from one message to the next
        ASSERT_TRUE(c->send(sgcl::string(repeated)));
        auto m = c->receive();
        ASSERT_TRUE(m) << text(m.error().message());
        EXPECT_EQ(str(m->data), repeated);
    }
    std::string bin(300000, '\0');
    for (size_t i = 0; i < bin.size(); ++i) {
        bin[i] = char((i * 2654435761u) >> 24);   // hardly compressible
    }
    ASSERT_TRUE(c->send(bytes_of(bin)));
    EXPECT_EQ(str(c->receive()->data), bin);
    ASSERT_TRUE(c->send(""));
    EXPECT_EQ(text(c->receive()->text()), "");
    {
        std::lock_guard g(server.seen->lock);
        EXPECT_TRUE(server.seen->compression);
    }
    (void)c->close();
    // offered and not taken (the server's default), and taken but not offered
    EchoServer plain;
    auto p = direct().websocket(plain.url(), co);
    ASSERT_TRUE(p);
    EXPECT_FALSE(p->compression());
    EXPECT_TRUE(p->send("plain") && p->receive());
    auto q = direct().websocket(server.url());
    ASSERT_TRUE(q);
    EXPECT_FALSE(q->compression());
    // a raw client: what it sends compressed is read, the bytes on the wire are compressed
    bool upgraded = false;
    auto r = server.raw("Sec-WebSocket-Extensions: permessage-deflate; client_no_context_takeover\r\n", "/ws", &upgraded);
    ASSERT_TRUE(upgraded);
    std::vector<uint8_t> hello = {0xf2, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00};
    std::string payload(hello.begin(), hello.end());
    r.send(frame(0xC1, payload, true));   // RSV1, text
    auto [b0, back] = r.next();
    EXPECT_EQ(b0, 0xC1);   // compressed back
    WsDeflate d(false, false);
    vector<byte> out;
    bool too_large = false;
    ASSERT_TRUE(d.decompress(reinterpret_cast<const uint8_t*>(back.data()), back.size(), out, 1000, too_large));
    EXPECT_EQ(str(out), "Hello");
    r.send(frame(0xC1, "\xFF\xFF\xFF", true));   // not DEFLATE
    EXPECT_EQ(r.close_code(), 1007);
}

TEST(WebSocket_Tests, MessageLimits) {
    ws::options so;
    so.max_message_bytes = 1000;
    EchoServer server(so);
    auto c = direct().websocket(server.url());
    ASSERT_TRUE(c);
    ASSERT_TRUE(c->send(sgcl::string(std::string(1000, 'a'))));   // at the limit
    EXPECT_EQ(c->receive()->data.size(), 1000u);
    ASSERT_TRUE(c->send(sgcl::string(std::string(1001, 'a'))));
    auto m = c->receive();
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), net::errc::websocket_closed);
    EXPECT_EQ(c->close_status(), 1009);
    // fragments that together pass it
    bool upgraded = false;
    auto r = server.raw("", "/ws", &upgraded);
    ASSERT_TRUE(upgraded);
    r.send(0x01, std::string(600, 'a'));
    r.send(0x80, std::string(600, 'a'));
    EXPECT_EQ(r.close_code(), 1009);
    // the client's limit
    ws::options co;
    co.max_message_bytes = 10;
    EchoServer big;
    auto small = direct().websocket(big.url(), co);
    ASSERT_TRUE(small);
    ASSERT_TRUE(small->send("more than ten bytes"));
    EXPECT_EQ(small->receive().error().code(), net::errc::body_too_large);
}

TEST(WebSocket_Tests, ManySendersOneReceiver) {
    EchoServer server;
    auto c = direct().websocket(server.url());
    ASSERT_TRUE(c);
    auto sender = [](ws c, int k) -> async::task<int> {
        int ok = 0;
        for (int i : range(50)) {
            ok += (bool)co_await c.async_send(sgcl::string("task " + std::to_string(k) + " message " + std::to_string(i)));
        }
        co_return ok;
    };
    auto receiver = [](ws c, int n) -> async::task<int> {
        int got = 0;
        for (int i : range(n)) {
            (void)i;
            auto m = co_await c.async_receive();
            if (!m || text(m->text()).rfind("task ", 0) != 0) {
                break;
            }
            ++got;
        }
        co_return got;
    };
    auto r = async::spawn(receiver(*c, 8 * 50));
    vector<async::task<int>> senders;
    for (int k : range(8)) {
        senders.push_back(async::spawn(sender(*c, k)));
    }
    int sent = 0;
    for (auto& s : senders) {
        sent += s.wait();
    }
    EXPECT_EQ(sent, 400);
    EXPECT_EQ(r.wait(), 400);
    (void)c->close();
}

TEST(WebSocket_Tests, ACloseWhileAReceiveWaits) {
    EchoServer server;
    auto c = direct().websocket(server.url());
    ASSERT_TRUE(c);
    auto receiver = [](ws c) -> async::task<std::string> {
        auto m = co_await c.async_receive();
        co_return m ? std::string("message") : text(m.error().message());
    };
    auto r = async::spawn(receiver(*c));
    std::this_thread::sleep_for(50ms);
    ASSERT_TRUE(c->close(1001, "leaving"));
    EXPECT_EQ(r.wait(), "websocket connection: stream closed");
    // the waiting receive read the server's close: its code is known (a
    // close nobody read ends at WsCloseWait with no code; the check was
    // the close's time under 3 s: RULES, tests under load)
    EXPECT_EQ(c->close_status(), 1001);
}

TEST(WebSocket_Tests, TheStopAndKeepAlive) {
    EchoServer server;
    async::stop_source source;
    ws::options co;
    co.stop = source.token();
    auto c = direct().websocket(server.url(), co);
    ASSERT_TRUE(c);
    EXPECT_TRUE(c->send("x") && c->receive());
    source.request_stop();
    auto m = c->receive();
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), std::errc::operation_canceled);
    (void)test_wait::eventually([&] { return !server.seen->end().empty(); });   // 30 s a net, not a measure
    {
        std::lock_guard g(server.seen->lock);
        EXPECT_EQ(server.seen->close_status, 1001);   // going away
    }

    // keep-alive: a peer heard keeps it; one that is silent loses it. The
    // keep-alive's time is the module's clock, a manual one here, so the
    // test moves it a ping interval at a time and nothing depends on how
    // fast the machine is (a ping of 50 ms in a window of 400 ms before,
    // then a ping a second in a window of three). A raw peer reads each
    // ping and answers it with a pong; then it pings the client and reads
    // the pong back, which says the client has read everything sent before
    // it, the answer included, before the clock moves again
    auto reading = [](ws c) -> async::task<std::string> {
        auto m = co_await c.async_receive();
        co_return m ? std::string("message") : text(m.error().message());
    };
    // (the clock installed before the dial: the time last heard is the
    // handshake's, at the clock's start, and the silences are exact)
    ws::options alive;
    alive.ping_interval = 1s;
    {
        async::manual_clock clock;
        clock.install();
        RawServer answering;
        auto client_task = async::spawn(direct().async_websocket(answering.url(), alive));
        Raw peer = answering.accept();
        auto k = client_task.wait();
        ASSERT_TRUE(k);
        auto waiting = async::spawn(reading(*k));   // the client's reads: control frames are handled under them
        for (int round = 0; round < 3; ++round) {
            clock.advance(1s);
            auto [b0, p] = peer.next();
            EXPECT_EQ(b0, 0x89) << "round " << round;   // the keep-alive's ping
            peer.send(0x8A, p);                      // answered
            peer.send(0x89, "sync");
            auto [c0, q] = peer.next();
            EXPECT_EQ(c0, 0x8A) << "round " << round;
            EXPECT_EQ(q, "sync");
        }
        EXPECT_FALSE(k->is_closed());   // three intervals, every one of them heard
        peer.send(0x88, std::string("\x03\xe8", 2));   // the peer closes, so the client's close waits for nothing
        (void)waiting.wait();
        (void)k->close();
        clock.uninstall();
    }
    {
        async::manual_clock clock;
        clock.install();
        RawServer silent;
        auto client_task = async::spawn(direct().async_websocket(silent.url(), alive));
        Raw peer = silent.accept();
        auto quiet = client_task.wait();
        ASSERT_TRUE(quiet);
        auto failure = [](ws c) -> async::task<std::pair<int, std::string>> {
            auto m = co_await c.async_receive();
            co_return m ? std::pair<int, std::string>(0, "message") : std::pair<int, std::string>(m.error().code().value(), text(m.error().message()));
        };
        auto lost = async::spawn(failure(*quiet));
        ASSERT_TRUE(test_wait::eventually([&] { return receiving(*quiet); }));   // the receive waits before the clock moves
        // a ping, and one interval for an answer that never comes: the
        // next look ends it (DESIGN 1246; before, two intervals unheard
        // were allowed, each with its ping, and the third ended it)
        clock.advance(1s);
        auto [b0, p] = peer.next();
        EXPECT_EQ(b0, 0x89);   // the ping it sent, masked
        EXPECT_EQ(p, "");
        std::this_thread::sleep_for(50ms);
        EXPECT_FALSE(lost.done());
        clock.advance(1s);
        ASSERT_TRUE(test_wait::eventually([&] { return lost.done(); }));
        auto [code, why] = lost.wait();
        EXPECT_EQ(code, ETIMEDOUT) << why;
        EXPECT_NE(why.find("no answer to a ping"), std::string::npos) << why;   // the keep-alive's end, not another
        EXPECT_NE(why.find("Operation timed out"), std::string::npos) << why;
        EXPECT_TRUE(quiet->is_closed());
        clock.uninstall();
    }
}

namespace {
    // A server of the module whose handler accepts with `o` and receives
    // until the end, its end's text kept in `seen`; GET /ok served beside
    // it, max_connections 1, so that a connection's place is seen given back
    struct PingServer {
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<Seen> seen = make_tracked<Seen>();

        explicit PingServer(const ws::options& o) {
            tracked_ptr<Seen> s = seen;
            tracked_ptr<ws::options> opts = make_tracked<ws::options>(o);
            srv.max_connections = 1;
            srv.route("/ok", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
            srv.route("/ws", [s, opts](net::http::request req, net::http::response_writer w) -> async::task<> {
                auto c = co_await ws::async_accept(req, w, *opts);
                if (!c) {
                    std::lock_guard g(s->lock);
                    s->ended = "accept: " + text(c.error().message());
                    co_return;
                }
                s->conn = *c;
                s->taken.store(true);
                for (;;) {
                    auto m = co_await c->async_receive();
                    if (!m) {
                        std::lock_guard g(s->lock);
                        s->ended = text(m.error().message());
                        co_return;
                    }
                    s->add(str(m->data));
                    if (!co_await c->async_send(m->data.as_slice())) {
                        co_return;
                    }
                }
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        // the handler's receive waits in a read (real time, 30 s a net)
        bool receive_waits() {
            return test_wait::eventually([&] { return seen->taken.load() && receiving(seen->conn); });
        }

        ~PingServer() {
            srv.close();
            (void)serving.wait();
        }

        Raw raw() {
            Raw r;
            r.c = *net::tcp::connect(listener.local_endpoint());
            r.masks = true;
            r.send("GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
            while (r.buf.find("\r\n\r\n") == std::string::npos && r.fill()) {
            }
            EXPECT_EQ(r.buf.rfind("HTTP/1.1 101", 0), 0u) << r.buf;
            r.buf.erase(0, r.buf.find("\r\n\r\n") + 4);
            return r;
        }

        // GET /ok answered (a place free) or the connection closed with
        // nothing (the place held); in real time, 30 s a net
        bool served() {
            auto c = *net::tcp::connect(listener.local_endpoint());
            (void)c.write(sgcl::string("GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
            auto t = async::spawn(c.async_read_all_text());
            (void)test_wait::eventually([&] { return t.done(); });
            (void)c.close();
            auto r = t.wait();
            return r && text(*r).find("\r\n\r\nok") != std::string::npos;
        }
    };

    void settle_clock(async::manual_clock& clock) {
        clock.advance(0ms);
        std::this_thread::sleep_for(20ms);
        clock.advance(0ms);
    }
}

// A server's WebSocket pings by default (30 s, DESIGN 1246): a peer silent
// after the upgrade gets a ping at 30 s, and with nothing of it by the next
// look, at 60 s, the connection is closed (ETIMEDOUT, "no answer to a
// ping") and its place given back. Before: no pings by default, the place
// held for good
TEST(WebSocket_Tests, AServersPingsCloseASilentPeer) {
    EXPECT_TRUE(ws::options().ping_interval == duration(30s));
    async::manual_clock clock;
    clock.install();
    {
        PingServer server{ws::options()};
        Raw peer = server.raw();
        EXPECT_FALSE(server.served());   // the WebSocket holds the one place
        ASSERT_TRUE(server.receive_waits());
        clock.advance(30s);
        auto [b0, p] = peer.next(true);
        ASSERT_EQ(b0, 0x89);   // the server's ping
        EXPECT_EQ(p, "");
        settle_clock(clock);
        EXPECT_TRUE(server.seen->end().empty());
        clock.advance(30s);
        ASSERT_TRUE(test_wait::eventually([&] { return !server.seen->end().empty(); }));
        EXPECT_NE(server.seen->end().find("no answer to a ping"), std::string::npos) << server.seen->end();
        EXPECT_NE(server.seen->end().find("Operation timed out"), std::string::npos) << server.seen->end();
        EXPECT_TRUE(peer.ends());
        clock.advance(1s);   // the place of a connection taken over is looked at each second (http::server's hold_place)
        settle_clock(clock);
        EXPECT_TRUE(test_wait::eventually([&] { return server.served(); }));   // its place given back
    }
    clock.uninstall();
}

// A peer that answers each ping stays: four intervals, each ping ponged;
// the peer then pings the server and reads the pong back, which says the
// server has read the answer before the clock moves again
TEST(WebSocket_Tests, AServersPeerThatAnswersPingsStays) {
    async::manual_clock clock;
    clock.install();
    {
        PingServer server{ws::options()};
        Raw peer = server.raw();
        for (int round = 0; round < 4; ++round) {
            clock.advance(30s);
            auto [b0, p] = peer.next(true);
            ASSERT_EQ(b0, 0x89) << "round " << round;
            peer.send(0x8A, p);
            peer.send(0x89, "sync");
            auto [c0, q] = peer.next();
            EXPECT_EQ(c0, 0x8A) << "round " << round;
            EXPECT_EQ(q, "sync");
        }
        EXPECT_TRUE(server.seen->end().empty()) << server.seen->end();
        peer.send(0x82, "still here");
        auto [d0, echo] = peer.next();
        EXPECT_EQ(d0, 0x82);
        EXPECT_EQ(echo, "still here");
        peer.send(0x88, close_payload(1000));
        EXPECT_EQ(peer.close_code(), 1000);
    }
    clock.uninstall();
}

// The program's own interval keeps its meaning (a ping at 10 s, closed at
// 20 s), and zero is none (no ping in ten minutes, the connection open)
TEST(WebSocket_Tests, AServersOwnPingIntervalAndZero) {
    async::manual_clock clock;
    clock.install();
    {
        ws::options o;
        o.ping_interval = 10s;
        PingServer server(o);
        Raw peer = server.raw();
        ASSERT_TRUE(server.receive_waits());
        clock.advance(10s);
        auto [b0, p] = peer.next(true);
        ASSERT_EQ(b0, 0x89);
        settle_clock(clock);
        EXPECT_TRUE(server.seen->end().empty());
        clock.advance(10s);
        ASSERT_TRUE(test_wait::eventually([&] { return !server.seen->end().empty(); }));
        EXPECT_NE(server.seen->end().find("no answer to a ping"), std::string::npos) << server.seen->end();
    }
    {
        ws::options o;
        o.ping_interval = duration::zero();
        PingServer server(o);
        Raw peer = server.raw();
        for (int i = 0; i < 20; ++i) {
            clock.advance(30s);
            settle_clock(clock);
        }
        EXPECT_TRUE(server.seen->end().empty()) << server.seen->end();
        peer.send(0x82, "no pings");
        auto [b0, echo] = peer.next();
        EXPECT_EQ(b0, 0x82);   // the first frame to come: no ping before it
        EXPECT_EQ(echo, "no pings");
        peer.send(0x88, close_payload(1000));
        EXPECT_EQ(peer.close_code(), 1000);
    }
    clock.uninstall();
}

// A peer in the middle of one large frame cannot answer a ping inside it:
// the bytes of the frame's payload, as they come, count as the peer heard.
// 240 KB in pieces of 4 KB, one each 10 s of the clock, 600 s in all, past
// twenty pings: the message comes whole and is echoed
TEST(WebSocket_Tests, APeerInTheMiddleOfALargeFrameIsNotCut) {
    async::manual_clock clock;
    clock.install();
    {
        PingServer server{ws::options()};
        Raw peer = server.raw();
        std::string payload(240 * 1024, '\0');
        for (size_t i = 0; i < payload.size(); ++i) {
            payload[i] = char('a' + i % 26);
        }
        const std::string whole = frame(0x82, payload, true);
        constexpr size_t Piece = 4 * 1024;
        const size_t header = whole.size() - payload.size();
        peer.send(whole.substr(0, header + Piece));
        for (size_t at = header + Piece; at < whole.size(); at += Piece) {
            clock.advance(10s);
            settle_clock(clock);
            ASSERT_TRUE(server.seen->end().empty()) << "at " << at << ": " << server.seen->end();
            peer.send(whole.substr(at, Piece));
        }
        for (;;) {
            auto [b0, p] = peer.next();
            if (b0 == 0x89) {
                continue;   // the pings sent meanwhile
            }
            EXPECT_EQ(b0, 0x82);
            EXPECT_TRUE(p == payload) << p.size();
            break;
        }
        EXPECT_TRUE(server.seen->end().empty()) << server.seen->end();
        peer.send(0x88, close_payload(1000));
        EXPECT_EQ(peer.close_code(), 1000);
    }
    clock.uninstall();
}

namespace {
    // A server whose handler accepts and hands its connection to the test,
    // which sends and receives on it from its own thread, as a program that
    // only sends or that stops receiving for a while does
    struct HandServer {
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<Seen> seen = make_tracked<Seen>();

        explicit HandServer(const ws::options& o = ws::options()) {
            tracked_ptr<Seen> s = seen;
            tracked_ptr<ws::options> opts = make_tracked<ws::options>(o);
            srv.route("/ws", [s, opts](net::http::request req, net::http::response_writer w) -> async::task<> {
                auto c = co_await ws::async_accept(req, w, *opts);
                if (c) {
                    s->conn = *c;
                    s->taken.store(true);
                }
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~HandServer() {
            srv.close();
            (void)serving.wait();
        }

        Raw raw() {
            Raw r;
            r.c = *net::tcp::connect(listener.local_endpoint());
            r.masks = true;
            r.send("GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
            while (r.buf.find("\r\n\r\n") == std::string::npos && r.fill()) {
            }
            EXPECT_EQ(r.buf.rfind("HTTP/1.1 101", 0), 0u) << r.buf;
            r.buf.erase(0, r.buf.find("\r\n\r\n") + 4);
            return r;
        }
    };

    // A scenario on both ends of the library, the default options (a ping
    // each 30 s) and the module's clock a manual one: `mine` a server's
    // connection, then a client's, `peer` a raw end of frames. A connection
    // the scenario leaves open is ended by the peer's close first, so that
    // the close's handshake waits for nothing
    template<class F>
    void on_both_sides(F&& scenario) {
        auto end = [](ws& mine, Raw& peer) {
            if (!mine.is_closed()) {
                peer.send(0x88, close_payload(1000));
                (void)mine.close();
            }
        };
        {
            SCOPED_TRACE("server");
            async::manual_clock clock;
            clock.install();
            HandServer server;
            Raw peer = server.raw();
            ASSERT_TRUE(test_wait::eventually([&] { return server.seen->taken.load(); }));
            ws mine = server.seen->conn;
            scenario(mine, peer, clock);
            end(mine, peer);
        }
        {
            SCOPED_TRACE("client");
            async::manual_clock clock;
            clock.install();
            RawServer rs;
            auto dial = async::spawn(direct().async_websocket(rs.url()));
            Raw peer = rs.accept();
            auto k = dial.wait();
            ASSERT_TRUE(k);
            ws mine = *k;
            scenario(mine, peer, clock);
            end(mine, peer);
        }
    }
}

// A side that only sends keeps its connection (DESIGN 1246, round 2): its
// keep-alive pings each 30 s and the peer answers, but no receive reads the
// pongs, and only a waiting receive is judged. Four intervals, a message in
// each, every one read by the peer. Before: closed at 60 s with "no answer
// to a ping", the pongs lying unread
TEST(WebSocket_Tests, ASideThatOnlySendsKeepsItsConnection) {
    on_both_sides([](ws& mine, Raw& peer, async::manual_clock& clock) {
        for (int i = 0; i < 4; ++i) {
            clock.advance(30s);
            settle_clock(clock);
            const std::string m = "m" + std::to_string(i);
            ASSERT_TRUE(mine.send(m)) << "message " << i;
            for (;;) {
                auto [b0, p] = peer.next(true);
                ASSERT_NE(b0, 0) << "the connection ended before message " << i;
                if (b0 == 0x89) {
                    peer.send(0x8A, p);   // a ping answered
                    continue;
                }
                EXPECT_EQ(b0, 0x81);
                EXPECT_EQ(p, m);
                break;
            }
        }
        settle_clock(clock);
        EXPECT_FALSE(mine.is_closed());
    });
}

// A side that takes a message and runs no receive for four intervals gets
// the peer's next message: the pongs that came meanwhile are read with it.
// Before: closed at 60 s, the next receive failed
TEST(WebSocket_Tests, ASideThatStopsReceivingForAWhileGetsTheNextMessage) {
    on_both_sides([](ws& mine, Raw& peer, async::manual_clock& clock) {
        peer.send(0x81, "one");
        auto first = mine.receive();
        ASSERT_TRUE(first);
        EXPECT_EQ(str(first->data), "one");
        for (int i = 0; i < 4; ++i) {
            clock.advance(30s);
            auto [b0, p] = peer.next(true);
            ASSERT_EQ(b0, 0x89) << "interval " << i;   // the ping, answered
            peer.send(0x8A, p);
        }
        settle_clock(clock);
        EXPECT_FALSE(mine.is_closed());
        peer.send(0x81, "two");
        auto second = mine.receive();
        ASSERT_TRUE(second) << text(second.error().message());
        EXPECT_EQ(str(second->data), "two");
    });
}

// The rule's limit: a silent peer whose side runs no receive is not closed
// by the keep-alive (nothing is judged while no receive waits; the pings
// keep going), and close() still ends it within the close handshake's
// bound (WsCloseWait, 5 s of the clock). A silent peer under a waiting
// receive is closed as before (AServersPingsCloseASilentPeer, the client in
// TheStopAndKeepAlive)
TEST(WebSocket_Tests, ASilentPeerWithNoReceiveWaitingIsLeftToTheClose) {
    on_both_sides([](ws& mine, Raw& peer, async::manual_clock& clock) {
        for (int i = 0; i < 4; ++i) {
            clock.advance(30s);
            settle_clock(clock);
        }
        EXPECT_FALSE(mine.is_closed());   // the limit, asserted as such
        auto closing = async::spawn(mine.async_close());
        // its close sent and its deadline set, it reads for the peer's close
        ASSERT_TRUE(test_wait::eventually([&] { return receiving(mine); }));
        EXPECT_FALSE(closing.done());
        clock.advance(5s);
        ASSERT_TRUE(test_wait::eventually([&] { return closing.done(); }));
        (void)closing.wait();
        EXPECT_TRUE(mine.is_closed());
        (void)peer;
    });
}

namespace {
    // A server whose handler accepts with `o` and returns: the WebSocket let
    // go of without close(), as a handler that throws or returns early
    // leaves it; a weak_ptr to its state kept. GET /ok beside it,
    // max_connections 1
    struct DropServer {
        struct Dropped {
            weak_ptr<net::http::detail::WsImpl> state;
            // the state's end, held apart as the keep-alive and the stop's
            // watch hold it (it reaches nothing of the state), and the
            // state's address, hidden: no pointer word (probe 1382)
            tracked_ptr<async::detail::ChannelState<void>> done;
            std::atomic<uintptr_t> hidden_address{0};
            std::atomic<bool> taken{false};
            // the state held by the test while it waits for the pings of a
            // live connection (ADroppedConnectionIsCollected, and the weak
            // window's test), let go of before the collection that test is
            // about: a state nothing holds may be collected by any cycle,
            // and the keep-alive then ends the connection before the pings
            // (measured: 5 of 30 runs in the build with assertions, each
            // with the state expired at the missing ping; the order forced
            // by AConnectionCollectedBeforeItsFirstLookGetsNoPing)
            tracked_ptr<net::http::detail::WsImpl> held;
            std::atomic<bool> hold{false};   // set before the connection is made
        };

        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        tracked_ptr<Dropped> dropped = make_tracked<Dropped>();

        explicit DropServer(const ws::options& o) {
            tracked_ptr<Dropped> d = dropped;
            tracked_ptr<ws::options> opts = make_tracked<ws::options>(o);
            srv.max_connections = 1;
            srv.route("/ok", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
            srv.route("/ws", [d, opts](net::http::request req, net::http::response_writer w) -> async::task<> {
                auto c = co_await ws::async_accept(req, w, *opts);
                if (c) {
                    d->state = weak_ptr<net::http::detail::WsImpl>(net::http::detail::WebSocketAccess::impl(*c));
                    d->done = net::http::detail::WebSocketAccess::impl(*c)->done;
                    d->hidden_address.store(~(uintptr_t)net::http::detail::WebSocketAccess::impl(*c).get());
                    if (d->hold.load()) {
                        d->held = net::http::detail::WebSocketAccess::impl(*c);
                    }
                    d->taken.store(true);
                }
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~DropServer() {
            srv.close();
            (void)serving.wait();
        }

        Raw raw() {
            Raw r;
            r.c = *net::tcp::connect(listener.local_endpoint());
            r.masks = true;
            r.send("GET /ws HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                   "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n");
            while (r.buf.find("\r\n\r\n") == std::string::npos && r.fill()) {
            }
            EXPECT_EQ(r.buf.rfind("HTTP/1.1 101", 0), 0u) << r.buf;
            r.buf.erase(0, r.buf.find("\r\n\r\n") + 4);
            return r;
        }

        bool served() {
            auto c = *net::tcp::connect(listener.local_endpoint());
            (void)c.write(sgcl::string("GET /ok HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"));
            auto t = async::spawn(c.async_read_all_text());
            (void)test_wait::eventually([&] { return t.done(); });
            (void)c.close();
            auto r = t.wait();
            return r && text(*r).find("\r\n\r\nok") != std::string::npos;
        }
    };
}

// A WebSocket the program lets go of without close() is collected with the
// default pings on, and with a stop given: the keep-alive and the stop's
// watch hold its state by a weak_ptr (RULES 3.4). Two intervals of pings,
// each answered while the test holds the state, then the state let go of
// and a collection: the state gone, the peer sees the end, the server's
// place given back; the stop requested after does nothing.
// Before: the keep-alive held the state for as long as the peer answered,
// and its place with it (DESIGN 1246, round 3; the review's D1)
TEST(WebSocket_Tests, ADroppedConnectionIsCollected) {
    for (bool with_stop : {false, true}) {
        SCOPED_TRACE(with_stop ? "with a stop" : "pings alone");
        async::manual_clock clock;
        clock.install();
        {
            async::stop_source stop;
            ws::options o;
            if (with_stop) {
                o.stop = stop.token();
            }
            DropServer server(o);
            server.dropped->hold.store(true);
            Raw peer = server.raw();
            ASSERT_TRUE(test_wait::eventually([&] { return server.dropped->taken.load(); }));
            for (int i = 0; i < 2; ++i) {
                clock.advance(30s);
                auto [b0, p] = peer.next(true);
                ASSERT_EQ(b0, 0x89) << "interval " << i;
                peer.send(0x8A, p);
            }
            server.dropped->held = nullptr;   // the program's last hold let go of
            settle_clock(clock);
            EXPECT_TRUE(test_wait::eventually([&] {
                collector::force_collect(true);
                return server.dropped->state.expired();
            })) << "the connection the program let go of is held";
            EXPECT_TRUE(peer.ends_in_time());
            clock.advance(1s);   // the place of a connection taken over is looked at each second (hold_place)
            settle_clock(clock);
            EXPECT_TRUE(test_wait::eventually([&] { return server.served(); }));
            stop.request_stop();
            settle_clock(clock);
        }
        clock.uninstall();
    }
}

// The order ADroppedConnectionIsCollected met before it held the state
// (DESIGN 1479; 7 of 30 runs on 79a9adba4 in the build with assertions,
// "no ping at the interval"), forced: a state the program let go of right
// after the upgrade, a cycle before the first look. The look finds it gone
// and tells its end (`done` closed): no ping at the interval, the peer sees
// the end. Held through the same cycles, the state stays and the ping comes:
// only a state nothing holds loses its pings, as the library promises
TEST(WebSocket_Tests, AConnectionCollectedBeforeItsFirstLookGetsNoPing) {
    for (bool held : {false, true}) {
        SCOPED_TRACE(held ? "held" : "let go of");
        async::manual_clock clock;
        clock.install();
        {
            DropServer server{ws::options()};
            server.dropped->hold.store(held);
            Raw peer = server.raw();
            ASSERT_TRUE(test_wait::eventually([&] { return server.dropped->taken.load(); }));
            tracked_ptr<async::detail::ChannelState<void>> done = server.dropped->done;
            ASSERT_TRUE(done);
            if (held) {
                for (int i = 0; i < 3; ++i) {
                    collector::force_collect(true);
                }
                EXPECT_FALSE(server.dropped->state.expired());
                EXPECT_FALSE(done->closed());   // nothing has looked yet
            } else {
                EXPECT_TRUE(test_wait::eventually([&] {
                    collector::force_collect(true);
                    return server.dropped->state.expired();
                }));
            }
            clock.advance(30s);
            auto [b0, p] = peer.next(true);
            if (held) {
                EXPECT_EQ(b0, 0x89);   // the ping
                EXPECT_FALSE(done->closed());
                server.dropped->held = nullptr;
            } else {
                EXPECT_EQ(b0, 0) << "a frame of a connection collected";   // the end, no ping
                EXPECT_TRUE(test_wait::eventually([&] { return done->closed(); }));   // the look found it gone
            }
            settle_clock(clock);
        }
        clock.uninstall();
    }
}

#if !defined(NDEBUG)
namespace {
    // The weak phase's window, held open at the dropped state's cell: the
    // collector's thread stops before the settling decides the first cell
    // whose target is the state (every cell of the cycle is blocked then,
    // none of the state's is decided) until the test lets it go on
    struct WsWindow {
        static inline std::atomic<uintptr_t> hidden_address{0};
        static inline std::atomic<bool> armed{false};
        static inline std::atomic<bool> open{false};
        static inline std::atomic<bool> release{false};

        static void hook(void* target, int step) noexcept {
            if (step != 3 || ~(uintptr_t)target != hidden_address.load() || !armed.exchange(false)) {
                return;
            }
            open.store(true);
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);   // a net: the test lets go
            while (!release.load() && std::chrono::steady_clock::now() < end) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    };
}

// PROBE 1382. A WebSocket let go of without close(), with a stop given,
// whose keep-alive looks while the cycle that found the state unreachable
// has not settled: the look's lock() is null and expired() is still false.
// The keep-alive must tell the state's end all the same, or the stop's watch
// waits for its stop token with its frame, for the server's life. Asserted:
// the end's object is closed (what wakes the watch). On the design with the
// caller as package 1381 has it (`if (!ended && w.expired()) done->close()`)
// the keep-alive returns without closing: this test fails at its last line
TEST(WebSocket_Tests, ADroppedConnectionsLookInsideTheWeakWindowEndsItsWatch) {
    async::manual_clock clock;
    clock.install();
    {
        async::stop_source stop;
        ws::options o;
        o.stop = stop.token();
        DropServer server(o);
        // held through the pings, as ADroppedConnectionIsCollected holds it:
        // a state nothing holds may be collected by any cycle before them
        // (AConnectionCollectedBeforeItsFirstLookGetsNoPing), and let go of
        // before the window this test is about
        server.dropped->hold.store(true);
        Raw peer = server.raw();
        ASSERT_TRUE(test_wait::eventually([&] { return server.dropped->taken.load(); }));
        // the ping task stores ping_out last, after its write: a look that
        // met the ping of the interval before still out would start none
        auto ping_written = [&] {
            return test_wait::eventually([&] {
                tracked_ptr<net::http::detail::WsImpl> s = server.dropped->state.lock();
                return s && !s->ping_out.load();
            });
        };
        for (int i = 0; i < 2; ++i) {
            ASSERT_TRUE(ping_written()) << "interval " << i;
            clock.advance(30s);
            auto [b0, p] = peer.next(true);
            ASSERT_EQ(b0, 0x89) << "interval " << i;
            peer.send(0x8A, p);
        }
        ASSERT_TRUE(ping_written());
        server.dropped->held = nullptr;   // the program's last hold let go of
        settle_clock(clock);
        tracked_ptr<async::detail::ChannelState<void>> done = server.dropped->done;
        ASSERT_TRUE(done);
        EXPECT_FALSE(done->closed());
        WsWindow::hidden_address.store(server.dropped->hidden_address.load());
        WsWindow::open.store(false);
        WsWindow::release.store(false);
        WsWindow::armed.store(true);
        sgcl::detail::Collector::debug_weak_cell_hook = &WsWindow::hook;
        // collections on a thread of their own until the window stands open
        // (the cycle that blocks the state's cells), and through it
        std::atomic<bool> stop_collecting{false};
        std::thread collecting([&stop_collecting] {
            while (!stop_collecting.load()) {
                collector::force_collect(true);
            }
        });
        bool opened = test_wait::eventually([] { return WsWindow::open.load(); });
        bool expired_in_window = server.dropped->state.expired();
        bool locks_in_window = false;
        bool closed_in_window = false;
        if (opened) {
            {
                tracked_ptr<net::http::detail::WsImpl> s = server.dropped->state.lock();
                locks_in_window = static_cast<bool>(s);
            }
            // the keep-alive's look, inside the window
            clock.advance(30s);
            closed_in_window = test_wait::eventually([&] {
                clock.advance(0ms);
                return done->closed();
            }, std::chrono::seconds(3));
        }
        WsWindow::release.store(true);
        stop_collecting.store(true);
        collecting.join();
        sgcl::detail::Collector::debug_weak_cell_hook = nullptr;
        ASSERT_TRUE(opened) << "not placed: no cycle blocked the dropped state's cells";
        EXPECT_FALSE(expired_in_window) << "the window: blocked, not expired";
        EXPECT_FALSE(locks_in_window) << "the window: lock() is null";
        EXPECT_TRUE(test_wait::eventually([&] {
            collector::force_collect(true);
            return server.dropped->state.expired();
        })) << "the connection the program let go of is held";
        EXPECT_TRUE(peer.ends_in_time());
        // the look fell inside the window or comes now (its time is past):
        // either way the state's end is told
        bool closed_after_release = test_wait::eventually([&] {
            clock.advance(0ms);
            return done->closed();
        }, std::chrono::seconds(3));
        // Two more intervals, the weak pointer expired by now: a keep-alive
        // still waiting would look, find it expired and close the end's
        // object; one that returned inside the window is not there to look
        for (int i = 0; i < 2 && !done->closed(); ++i) {
            clock.advance(30s);
            settle_clock(clock);
        }
        bool closed_two_intervals_later = test_wait::eventually([&] {
            clock.advance(0ms);
            return done->closed();
        }, std::chrono::seconds(3));
        std::fprintf(stderr, "WSWINDOW closed_in_window=%d closed_after_release=%d closed_two_intervals_later=%d\n", int(closed_in_window), int(closed_after_release), int(closed_two_intervals_later));
        EXPECT_TRUE(closed_two_intervals_later) << "the keep-alive ended without telling the state's end: the stop's watch waits for its stop token";
        clock.advance(1s);
        settle_clock(clock);
        EXPECT_TRUE(test_wait::eventually([&] { return server.served(); }));
        stop.request_stop();
        settle_clock(clock);
    }
    clock.uninstall();
}
#endif

// A message whose writing takes longer than the interval, to a peer that
// reads it steadily and sends nothing meanwhile, is not cut: the ping
// waits behind it and is judged only from the moment it went out. 4 MiB,
// the peer taking 64 KB each 10 s of the clock (about 640 s, twenty
// intervals) and, once the frame is handed whole to the system, what the
// buffers hold ahead of the ping in the same step (the limit: a peer
// slower than the buffers per interval is closed, DESIGN 1246 round 3), a
// receive waiting all along; the ping after the frame answered and read
// by the receive, then a message of the peer's received. Before: closed at
// 60 s with "no answer to a ping", the ping never written (DESIGN 1246,
// round 3; the review's D2)
TEST(WebSocket_Tests, ALargeSendSlowerThanTheIntervalIsNotCut) {
    on_both_sides([](ws& mine, Raw& peer, async::manual_clock& clock) {
        // the systems' buffers small, the frame's writing the longer (the
        // peer's window advertised before stays: 192 to 208 KB measured at
        // the first step)
        for (auto [c, option] : {std::pair(mine.connection(), SO_SNDBUF), std::pair(peer.c, SO_RCVBUF)}) {
            const int fd = net::detail::ConnectionAccess::impl(c).socket_fd();
            int bytes = 16 * 1024;
            ASSERT_GE(fd, 0);
            ASSERT_EQ(::setsockopt(fd, SOL_SOCKET, option, &bytes, sizeof bytes), 0);
        }
        auto receive = async::spawn(mine.async_receive());
        ASSERT_TRUE(test_wait::eventually([&] { return receiving(mine); }));
        vector<byte> data(size_t(4) << 20);
        for (size_t i = 0; i < data.size(); ++i) {
            data[i] = byte(uint8_t('a' + i % 26));
        }
        auto sending = async::spawn(mine.async_send(data.as_slice()));
        size_t total = 0;   // the frame's bytes, once its header has come
        int steps = 0;
        for (;;) {
            ASSERT_LT(steps, 1000);
            clock.advance(10s);
            settle_clock(clock);
            if (mine.is_closed()) {
                std::string why = "?";
                if (receive.done()) {
                    auto r = receive.wait();
                    why = r ? std::string("a message") : text(r.error().message());
                }
                FAIL() << "closed after " << peer.buf.size() << " bytes, step " << steps << ": " << why;
            }
            // the frame handed whole: the rest read now, the ping behind it
            const size_t goal = total != 0 && sending.done() ? total : peer.buf.size() + 64 * 1024;
            while (peer.buf.size() < goal && (total == 0 || peer.buf.size() < total)) {
                ASSERT_TRUE(peer.fill_in_time()) << "the frame ended short";
                if (total == 0) {
                    WsFrame f;
                    const char* why = "";
                    if (parse_ws_frame(reinterpret_cast<const uint8_t*>(peer.buf.data()), peer.buf.size(), !peer.masks, true, f, why) == WsParse::frame) {
                        total = f.header + size_t(f.length);
                    }
                }
            }
            ++steps;
            if (total != 0 && peer.buf.size() >= total) {
                break;
            }
        }
        EXPECT_GT(steps * 10, 60);   // longer than two intervals
        auto [b0, p] = peer.next();
        ASSERT_EQ(b0, 0x82);
        EXPECT_EQ(p.size(), data.size());
        EXPECT_TRUE(p == str(data));
        ASSERT_TRUE(test_wait::eventually([&] { return sending.done(); }));
        EXPECT_TRUE(sending.wait());
        auto [c0, q] = peer.next(true);   // the ping, written once the frame was
        ASSERT_EQ(c0, 0x89);
        peer.send(0x8A, q);
        ASSERT_TRUE(test_wait::eventually([&] { return heard_since_ping(mine); }));   // the pong read
        clock.advance(30s);   // the look after: the ping answered
        settle_clock(clock);
        EXPECT_FALSE(mine.is_closed());
        peer.send(0x82, "after");
        ASSERT_TRUE(test_wait::eventually([&] { return receive.done(); }));
        auto got = receive.wait();
        ASSERT_TRUE(got) << text(got.error().message());
        EXPECT_EQ(str(got->data), "after");
        EXPECT_FALSE(mine.is_closed());
    });
}

namespace {
    // Between the ping's write and the stores of its marks (the hook of
    // ws_ping), once: the hook takes the read the receive waits in
    // (`pong_stage` 1: the peer may read the ping now), waits until that
    // read has taken a frame (the pong, the only frame the peer sends) and
    // the receive waits in its next one, then 1 ms of the clock more, so
    // that the pong is read and stamped before the marks, at an earlier
    // time. The wait of a worker in the library, parked; a net of 30 s
    // (stage -1: the pong was not read; -2: no receive waited)
    std::atomic<bool> pong_hook_armed{false};
    std::atomic<int> pong_stage{0};

    void wait_for_the_pong(const net::http::detail::WsImpl& s) {
        if (!pong_hook_armed.exchange(false)) {
            return;
        }
        const uint64_t before = s.read_pending.load();
        if (before == 0) {
            pong_stage.store(-2);
            return;
        }
        pong_stage.store(1);
        sgcl::detail::parked([&] {
            const auto until = std::chrono::steady_clock::now() + 30s;
            for (;;) {
                const uint64_t r = s.read_pending.load();
                if (r != 0 && r != before) {
                    break;
                }
                if (std::chrono::steady_clock::now() > until) {
                    pong_stage.store(-1);
                    return;
                }
                std::this_thread::sleep_for(1ms);
            }
            std::this_thread::sleep_for(1ms);   // the marks' time later than the pong's
            pong_stage.store(2);
        });
    }

    struct PongHook {
        PongHook() {
            pong_stage.store(0);
            pong_hook_armed.store(true);
            net::http::detail::ws_ping_written_test_hook.store(&wait_for_the_pong);
        }

        ~PongHook() {
            pong_hook_armed.store(false);
            net::http::detail::ws_ping_written_test_hook.store(nullptr);
        }
    };
}

// A peer that answers a ping at once stays: its pong read between the
// ping's write and the stores of the ping's marks (a hook holds the ping
// there until the receive has read the pong) counts as the answer, and the
// look one interval later sends the next ping instead of closing. The
// module's clock is the real one here (a held worker holds a manual
// clock's move), the interval 3 s; the order of the marks is the hook's,
// so the result depends on no timing. Before: the marks, taken after the
// write, recorded the receive's next read and a later time, so the pong
// counted as heard before its ping and the connection was closed with "no
// answer to a ping" (the re-review measured 122 and 153 of 200 clients
// answering at once, a ping each 100 ms for 30 s) (DESIGN 1246, round 4;
// the re-review's R1)
TEST(WebSocket_Tests, APongReadAsThePingIsWrittenAnswersIt) {
    ws::options o;
    o.ping_interval = 3s;
    auto scenario = [](ws& mine, Raw& peer) {
        auto receive = async::spawn(mine.async_receive());
        ASSERT_TRUE(test_wait::eventually([&] { return pong_stage.load() != 0; }));   // the first ping written, held
        ASSERT_EQ(pong_stage.load(), 1) << "no receive waited at the first ping";
        auto [b0, p] = peer.next(true);
        ASSERT_EQ(b0, 0x89);
        peer.send(0x8A, p);   // answered at once
        ASSERT_TRUE(test_wait::eventually([&] { return pong_stage.load() != 1; }));
        ASSERT_EQ(pong_stage.load(), 2) << "the pong was not read while the ping's marks waited";
        auto [c0, q] = peer.next(true);   // the next look's: its ping, not a close
        EXPECT_EQ(c0, 0x89) << "a pong read as its ping was written counted as heard before it";
        EXPECT_FALSE(mine.is_closed());
        if (c0 == 0x89) {
            peer.send(0x8A, q);
        }
        peer.send(0x82, "after");
        ASSERT_TRUE(test_wait::eventually([&] { return receive.done(); }));
        auto got = receive.wait();
        ASSERT_TRUE(got) << text(got.error().message());
        EXPECT_EQ(str(got->data), "after");
        peer.send(0x88, close_payload(1000));
        (void)mine.close();
    };
    {
        SCOPED_TRACE("server");
        PongHook hook;
        HandServer server(o);
        Raw peer = server.raw();
        ASSERT_TRUE(test_wait::eventually([&] { return server.seen->taken.load(); }));
        ws mine = server.seen->conn;
        scenario(mine, peer);
    }
    {
        SCOPED_TRACE("client");
        PongHook hook;
        RawServer rs;
        auto dial = async::spawn(direct().async_websocket(rs.url(), o));
        Raw peer = rs.accept();
        auto k = dial.wait();
        ASSERT_TRUE(k);
        ws mine = *k;
        scenario(mine, peer);
    }
}

TEST(WebSocket_Tests, PingsArePongedAndConnectRefusals) {
    RawServer rs;
    auto client_task = async::spawn(direct().async_websocket(rs.url()));
    std::string request;
    Raw peer = rs.accept("", "", &request);
    auto c = client_task.wait();
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_NE(request.find("GET /x HTTP/1.1\r\n"), std::string::npos);
    EXPECT_NE(request.find("Upgrade: websocket\r\n"), std::string::npos);
    EXPECT_NE(request.find("Sec-WebSocket-Version: 13\r\n"), std::string::npos);
    EXPECT_EQ(request.find("Sec-WebSocket-Extensions"), std::string::npos);   // not offered by default
    peer.send(0x89, "are you there");
    peer.send(0x81, "after the ping");
    auto m = c->receive();   // the ping answered on the way
    ASSERT_TRUE(m);
    EXPECT_EQ(text(m->text()), "after the ping");
    auto [b0, p] = peer.next();
    EXPECT_EQ(b0, 0x8A);
    EXPECT_EQ(p, "are you there");
    ASSERT_TRUE(c->ping(bytes_of("mine")));
    auto [b1, p1] = peer.next();
    EXPECT_EQ(b1, 0x89);
    EXPECT_EQ(p1, "mine");
    EXPECT_EQ(c->ping(bytes_of(std::string(126, 'p'))).error().code(), std::errc::invalid_argument);
    peer.send(0x8A, "unasked pong");   // a pong nobody asked for is fine
    peer.send(0x82, "x");
    EXPECT_TRUE(c->receive());

    // answers that are not an upgrade
    auto refused = [&](const std::string& answer) {
        auto t = async::spawn(direct().async_websocket(rs.url()));
        Raw p2 = rs.accept("", answer);
        auto r = t.wait();
        return r ? std::string("connected") : text(r.error().message());
    };
    EXPECT_NE(refused("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n").find("404: the status is not 101"), std::string::npos);
    EXPECT_NE(refused("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: bad\r\n\r\n")
                  .find("a Sec-WebSocket-Accept not of the key"),
              std::string::npos);
    EXPECT_NE(refused("garbage\r\n\r\n").find("malformed HTTP response"), std::string::npos);
    // schemes and URLs
    EXPECT_EQ(ws::connect("ftp://x/").error().code(), net::errc::unsupported_scheme);
    EXPECT_EQ(ws::connect("not a url").error().code(), net::errc::invalid_url);
    auto gone = RawServer();
    auto url = gone.url();
    gone.listener.close();
    EXPECT_EQ(direct().websocket(url).error().code(), std::errc::connection_refused);
    // the first frames behind the 101, in its write: read, not lost with the head
    auto t = async::spawn(direct().async_websocket(rs.url()));
    Raw p3 = rs.accept("", "", nullptr, frame(0x81, "first", false) + frame(0x82, "second", false));
    auto early = t.wait();
    ASSERT_TRUE(early);
    EXPECT_EQ(text(early->receive()->text()), "first");
    EXPECT_EQ(str(early->receive()->data), "second");
    (void)p3;
}

// --- Autobahn's manner: the server -------------------------------------------

TEST(WebSocketCases_Tests, TheServerOnFramesOfEveryKind) {
    EchoServer server;
    auto upgraded = [&]() {
        bool ok = false;
        auto r = server.raw("", "/ws", &ok);
        EXPECT_TRUE(ok);
        return r;
    };
    {   // fragmentation, a ping among the fragments (5.6, 5.15)
        auto r = upgraded();
        r.send(0x01, "frag");
        r.send(0x89, "ping");
        r.send(0x00, "men");
        r.send(0x80, "ted");
        auto [b0, p] = r.next();
        EXPECT_EQ(b0, 0x8A);
        EXPECT_EQ(p, "ping");
        auto [b1, m] = r.next();
        EXPECT_EQ(b1, 0x81);
        EXPECT_EQ(m, "fragmented");
        r.send(0x88, close_payload(1000));
        EXPECT_EQ(r.close_code(), 1000);
        EXPECT_TRUE(r.ends());
    }
    {   // fragments of one byte, a text cut inside a character
        auto r = upgraded();
        std::string euro = "\xE2\x82\xAC";
        r.send(0x01, euro.substr(0, 1));
        r.send(0x00, euro.substr(1, 1));
        r.send(0x80, euro.substr(2, 1));
        EXPECT_EQ(r.next().second, euro);
    }
    auto failed = [&](std::vector<std::string> frames) {
        auto r = upgraded();
        for (auto& f : frames) {
            r.send(f);
        }
        return r.close_code();
    };
    EXPECT_EQ(failed({frame(0x80, "x", true)}), 1002);                                   // a continuation with no message
    EXPECT_EQ(failed({frame(0x01, "a", true), frame(0x81, "b", true)}), 1002);           // a message inside another
    EXPECT_EQ(failed({frame(0x83, "", true)}), 1002);                                    // a reserved opcode
    EXPECT_EQ(failed({frame(0x8B, "", true)}), 1002);
    EXPECT_EQ(failed({frame(0xC1, "x", true)}), 1002);                                   // RSV1 not agreed
    EXPECT_EQ(failed({frame(0x91, "x", true)}), 1002);                                   // RSV3
    EXPECT_EQ(failed({frame(0x89, std::string(126, 'p'), true)}), 1002);                 // a ping of 126 bytes
    EXPECT_EQ(failed({frame(0x09, "p", true)}), 1002);                                   // a ping fragmented
    EXPECT_EQ(failed({frame(0x81, "unmasked", false)}), 1002);                           // a client's frame unmasked
    EXPECT_EQ(failed({frame(0x81, "\xCE\xBA\xE1\xBD\xB9\xED\xA0\x80", true)}), 1007);     // invalid UTF-8
    // fail fast: the first fragment's bad byte, the rest never sent
    EXPECT_EQ(failed({frame(0x01, "ok \xF5", true)}), 1007);
    EXPECT_EQ(failed({frame(0x01, "\xE2\x82", true), frame(0x80, "", true)}), 1007);    // a sequence open at the end
    // close frames (7.x)
    EXPECT_EQ(failed({frame(0x88, "", true)}), 1005);                     // no code: echoed without one
    EXPECT_EQ(failed({frame(0x88, "\x03", true)}), 1002);                 // one byte
    for (int code : {1000, 1001, 1002, 1003, 1007, 1008, 1009, 1010, 1011, 3000, 3999, 4000, 4999}) {
        EXPECT_EQ(failed({frame(0x88, close_payload(uint16_t(code), "r"), true)}), code) << code;
    }
    for (int code : {0, 999, 1004, 1005, 1006, 1015, 1016, 2000, 2999, 5000, 65535}) {
        EXPECT_EQ(failed({frame(0x88, close_payload(uint16_t(code)), true)}), 1002) << code;
    }
    EXPECT_EQ(failed({frame(0x88, close_payload(1000, "\xFF"), true)}), 1007);   // a reason not UTF-8
    // after the close nothing more is read: a frame behind it changes nothing
    EXPECT_EQ(failed({frame(0x88, close_payload(1000), true), frame(0x81, "after", true)}), 1000);
    // a length with its top bit
    auto r = upgraded();
    r.send(std::string("\x82\xFF\x80\0\0\0\0\0\0\0\x11\x22\x33\x44", 14));
    EXPECT_EQ(r.close_code(), 1002);
}

// --- and the client -----------------------------------------------------------

TEST(WebSocketCases_Tests, TheClientOnFramesOfEveryKind) {
    RawServer rs;
    auto connected = [&]() {
        auto t = async::spawn(direct().async_websocket(rs.url()));
        Raw p = rs.accept();
        auto c = t.wait();
        EXPECT_TRUE(c);
        return std::make_pair(std::move(p), *c);
    };
    {
        auto [peer, c] = connected();
        peer.send(0x01, "a");
        peer.send(0x89, "");
        peer.send(0x80, "b");
        auto m = c.receive();
        ASSERT_TRUE(m);
        EXPECT_EQ(text(m->text()), "ab");
        EXPECT_EQ(peer.next().first, 0x8A);
    }
    auto failed = [&](const std::string& bytes) {
        auto [peer, c] = connected();
        peer.send(bytes);
        auto m = c.receive();
        int code = peer.close_code();
        return std::make_pair(m ? std::string("message") : text(m.error().message()), code);
    };
    EXPECT_EQ(failed(frame(0x81, "masked", true)).second, 1002);   // a server's frame masked
    EXPECT_EQ(failed(frame(0x84, "", false)).second, 1002);
    EXPECT_EQ(failed(frame(0x81, "\xC0\x80", false)).second, 1007);
    auto too_long = failed(frame(0x8A, std::string(126, 'x'), false));
    EXPECT_EQ(too_long.second, 1002);
    EXPECT_EQ(too_long.first, "websocket a control frame longer than 125 bytes: WebSocket protocol violation");
    // the server closes: the client echoes, its receive says so
    auto [peer, c] = connected();
    peer.send(0x88, close_payload(4001, "server says bye"));
    auto m = c.receive();
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), net::errc::websocket_closed);
    EXPECT_EQ(c.close_status(), 4001);
    EXPECT_EQ(text(c.close_reason()), "server says bye");
    EXPECT_EQ(peer.close_code(), 4001);
    // the server ends the connection without a close: the error of the read
    auto [peer2, c2] = connected();
    (void)peer2.c.close();
    auto cut = c2.receive();
    ASSERT_FALSE(cut);
    EXPECT_EQ(cut.error().code(), io::errc::unexpected_eof);
}

// --- wss://, proxies ------------------------------------------------------------

// Every client dials the address its server listens on, the test
// certificate naming 127.0.0.1 too (DESIGN 1482)
TEST(WebSocket_Tests, OverTlsAndThroughProxies) {
    EchoServer secure(ws::options(), server_tls());
    net::http::client c = direct();
    c.tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
    auto s = c.websocket(secure.url("wss"));   // ALPN offers h2, the client asks for http/1.1 alone
    ASSERT_TRUE(s) << text(s.error().message());
    EXPECT_TRUE(s->send("over tls"));
    EXPECT_EQ(text(s->receive()->text()), "over tls");
    auto st = net::tls::state_of(s->connection());
    ASSERT_TRUE(st);
    EXPECT_EQ(text(st->alpn), "http/1.1");
    (void)s->close();
    net::http::client strict = direct();   // the system's roots: refused
    EXPECT_FALSE(strict.websocket(secure.url("wss")));

    EchoServer plain;
    auto proxy = HttpProxyServer::start();
    net::http::client via = direct();
    via.proxy = net::http::proxy(proxy->url());
    auto p = via.websocket(plain.url());   // ws:// through a CONNECT tunnel, never forwarded
    ASSERT_TRUE(p) << text(p.error().message());
    EXPECT_TRUE(p->send("tunnelled"));
    EXPECT_EQ(text(p->receive()->text()), "tunnelled");
    EXPECT_EQ(proxy->lines().back(), "CONNECT 127.0.0.1:" + std::to_string(plain.port()) + " HTTP/1.1");
    (void)p->close();
    via.tls.roots = c.tls.roots;
    auto ps = via.websocket(secure.url("wss"));
    ASSERT_TRUE(ps) << text(ps.error().message());
    EXPECT_TRUE(ps->send("wss tunnelled") && ps->receive());
    (void)ps->close();
    proxy->close();

    auto socks = Socks5TestServer::start();
    net::http::client sv = direct();
    sv.proxy = net::http::proxy(sgcl::string("socks5h://" + text(socks->address())));
    auto x = sv.websocket(plain.url("ws"));
    ASSERT_TRUE(x) << text(x.error().message());
    EXPECT_TRUE(x->send("socks") && x->receive());
    (void)x->close();
    socks->close();
}

TEST(WebSocket_Tests, TheTaskFormsAndTheDefaultClient) {
    EchoServer server;
    auto run = [](sgcl::string url) -> async::task<std::string> {
        auto c = co_await ws::async_connect(url);
        if (!c) {
            co_return text(c.error().message());
        }
        (void)co_await c->async_send("in a task");
        auto m = co_await c->async_receive();
        (void)co_await c->async_ping();
        (void)co_await c->async_close(1000, "done");
        co_return m ? text(m->text()) : text(m.error().message());
    };
    EXPECT_EQ(async::spawn(run(server.url())).wait(), "in a task");
    auto blocking = ws::connect(server.url());   // the process's client (the environment's proxy: none in the tests)
    if (blocking) {
        EXPECT_TRUE(blocking->send("b") && blocking->receive());
        (void)blocking->close();
    }
}

// --- interop: Go and curl ---------------------------------------------------------

TEST(WebSocketInterop_Tests, GoPeerBothWays) {
    if (go_peer().empty()) {
        GTEST_SKIP() << "no go to build the peer with";
    }
    for (bool deflate : {false, true}) {
        test_helpers::helper_process p("'" + go_peer() + "' server" + (deflate ? " deflate" : ""), test_helpers::ServeCap);   // stopped on every way out
        ASSERT_TRUE(p);
        const int port = p.read_port();
        ASSERT_GT(port, 0) << p.note();
        std::string base = "127.0.0.1:" + std::to_string(port);
        ws::options o;
        o.subprotocols = {sgcl::string("chat")};
        o.compression = deflate;
        auto c = direct().websocket(sgcl::string("ws://" + base + "/echo"), o);
        ASSERT_TRUE(c) << text(c.error().message());
        EXPECT_EQ(text(c->subprotocol()), "chat");
        EXPECT_EQ(c->compression(), deflate);
        for (int i = 0; i < 3; ++i) {
            ASSERT_TRUE(c->send(sgcl::string("hello go " + std::to_string(i))));
            EXPECT_EQ(text(c->receive()->text()), "hello go " + std::to_string(i));
        }
        std::string big(200000, 'g');
        for (size_t i = 0; i < big.size(); i += 101) {
            big[i] = char(i);
        }
        ASSERT_TRUE(c->send(bytes_of(big)));
        EXPECT_EQ(str(c->receive()->data), big);
        ASSERT_TRUE(c->send("frag:4"));   // Go fragments its answer, a ping among the frames
        EXPECT_EQ(text(c->receive()->text()), "fragmented");
        ASSERT_TRUE(c->send("close:4002"));
        auto m = c->receive();
        ASSERT_FALSE(m);
        EXPECT_EQ(c->close_status(), 4002);
        EXPECT_EQ(text(c->close_reason()), "bye");
        (void)direct().get(sgcl::string("http://" + base + "/quit"));
    }
    // Go's client against this server
    EchoServer server([] {
        ws::options o;
        o.subprotocols = {sgcl::string("chat")};
        return o;
    }());
    auto out = run("'" + go_peer() + "' client " + text(server.url()));
    EXPECT_EQ(out, "protocol: chat\ntext: hello\nbinary: 3 same=true\ntext: in three frames\nbinary: 100000 same=true\nclose: 1000\n");
}

TEST(WebSocketInterop_Tests, Curl) {
    if (!have("curl") || run("curl --version").find(" ws ") == std::string::npos) {
        GTEST_SKIP() << "curl without ws on this machine";
    }
    EchoServer server;
    // curl's ws support sends what stdin holds and prints what comes back
    auto out = run("printf 'hi' | curl -s --max-time 3 --no-buffer -T - " + text(server.url()));
    EXPECT_NE(out.find("hi"), std::string::npos);
}

// RFC 6455 §4.1: each subprotocol a token. One holding CR LF (taken from
// untrusted input) would start a field of its own in the handshake: refused
// with invalid_argument before anything is dialed
TEST(WebSocket_Tests, ASubprotocolThatIsNotATokenIsRefused) {
    RawServer rs;   // never accepted: the refusal comes first
    for (const char* bad : {"a\r\nX: y", "a b", "", "a,b", "\xC3\xA9", "chat"}) {   // the last: the same one twice
        SCOPED_TRACE(bad);
        net::http::websocket::options o;
        o.subprotocols = {sgcl::string("chat"), sgcl::string(bad)};
        o.handshake_timeout = 2 * second;   // a handshake sent would wait for an answer that never comes
        auto r = direct().websocket(rs.url(), o);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), std::errc::invalid_argument) << text(r.error().message());
    }
}

// Our close answered by a data frame and the peer's close in one write:
// the data frame is dropped as close() reads, the close behind it in the
// same buffer is read at once (its code kept), not waited for 5 s
TEST(WebSocket_Tests, ThePeersCloseBehindADroppedFrameIsSeen) {
    RawServer rs;
    auto t = async::spawn(direct().async_websocket(rs.url()));
    Raw peer = rs.accept();
    auto c = t.wait();
    ASSERT_TRUE(c) << text(c.error().message());
    auto closing = async::spawn(c->async_close());
    auto [b0, p] = peer.next();   // our close
    ASSERT_EQ(b0, 0x88);
    EXPECT_EQ(p, close_payload(1000));
    peer.send(frame(0x81, "late", false) + frame(0x88, close_payload(4001), false));
    EXPECT_TRUE(closing.wait());
    // the close read from the buffer: its code known (a close waited for
    // ends at WsCloseWait, 5 s, with none; the check was the time under
    // 2 s: RULES, tests under load)
    EXPECT_EQ(c->close_status(), 4001);
}

// An empty handle (default-constructed, or moved from one) dereferenced
// null, in noexcept getters too (the module review's D4; on 00ffad52c a
// SIGSEGV). Now every operation but operator bool and == throws the
// logic_error of an empty handle at the call, an async form before a task
// is made (DESIGN 1002, as net::connection's)
TEST(WebSocket_Tests, AnEmptyHandleThrowsLogicError) {
    namespace http = sgcl::net::http;
    http::websocket empty;
    http::websocket moved_from;
    http::websocket taken = std::move(moved_from);   // a move copies the word: both empty
    for (const http::websocket* w : {&empty, &moved_from, &taken}) {
        EXPECT_FALSE(bool(*w));
        EXPECT_TRUE(*w == http::websocket());
        const byte one[1] = {byte(1)};
        EXPECT_THROW((void)w->send("text"), std::logic_error);
        EXPECT_THROW((void)w->send(span<const byte>(one, 1)), std::logic_error);
        EXPECT_THROW((void)w->async_send(sgcl::string("text")), std::logic_error);
        EXPECT_THROW((void)w->async_send("text"), std::logic_error);
        EXPECT_THROW((void)w->async_send(slice<const byte>()), std::logic_error);
        EXPECT_THROW((void)w->receive(), std::logic_error);
        EXPECT_THROW((void)w->async_receive(), std::logic_error);
        EXPECT_THROW((void)w->ping(), std::logic_error);
        EXPECT_THROW((void)w->async_ping(), std::logic_error);
        EXPECT_THROW((void)w->close(), std::logic_error);
        EXPECT_THROW((void)w->close(1000, "bye"), std::logic_error);
        EXPECT_THROW((void)w->async_close(), std::logic_error);
        EXPECT_THROW((void)w->async_close(1000, "bye"), std::logic_error);
        EXPECT_THROW((void)w->subprotocol(), std::logic_error);
        EXPECT_THROW((void)w->compression(), std::logic_error);
        EXPECT_THROW((void)w->close_status(), std::logic_error);
        EXPECT_THROW((void)w->close_reason(), std::logic_error);
        EXPECT_THROW((void)w->is_closed(), std::logic_error);
        EXPECT_THROW((void)w->connection(), std::logic_error);
    }
    try {
        (void)empty.is_closed();
    } catch (const std::logic_error& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::http::websocket: an operation on an empty handle (default-constructed)");
    }
}
