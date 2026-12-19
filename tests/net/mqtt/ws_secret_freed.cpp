//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// mqtt's CONNECT over WebSocket with a password from the options (RULES
// 3.17, DESIGN 1033): the CONNECT is built in wiping storage and lent to
// the WebSocket's frame writer, which copies it masked (RFC 6455 §5.3) into
// a room of its own, the connection's scratch or the small frame's buffer.
// A frame carrying a secret has each of those copies zeroed when its write
// ends and goes uncompressed. The freed-block watch (tests/net/ssh/
// freed_watch.h, every thread's operator delete) looks for the password's
// windows plain and masked (add_masked: a signature the masking key does
// not change); the managed pages are scanned after. Three sizes: the small
// frame (<= 1 KiB, the scratch and one buffer), a middle one (the scratch,
// written in parts) and one past the scratch's 64 KiB (the room). The peer
// is the test's own on this thread: the handshake answered by hand, the
// frame read into a buffer zeroed after. On 2a30b3ac8 each size left the
// masked CONNECT in a freed block.
#include <sgcl/async/async.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/mqtt/client.h>
#include <sgcl/net/socket.h>
#include <src/net/http/detail/websocket.h>
#include <tests/managed_scan.h>
#include <tests/net/ssh/freed_watch.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
using sgcl_ssh_test::FreedPatterns;
using sgcl_ssh_test::FreedWatch;
using sgcl_ssh_test::freed_watch_works;

namespace {
    // A password of n characters, distinctive in every 32-byte window, of
    // letters and digits alone; reserved once, so no growth leaves a piece
    // of it in a freed block a later allocation reuses
    std::string password_of(size_t n, size_t seed) {
        std::string p;
        p.reserve(n + 4);
        for (size_t i = 0; p.size() < n; ++i) {
            p += char('A' + (i * 7 + 3 + seed) % 26);
            p += char('a' + (i * 11 + 5 + seed) % 26);
            p += char('0' + (i * 3 + 1 + seed) % 10);
            p += char('a' + (i * 5 + 2 + seed + i / 26) % 26);
        }
        p.resize(n);
        return p;
    }

    span<byte> room(uint8_t* p, size_t n) {
        return span<byte>(reinterpret_cast<byte*>(p), n);
    }

    span<const byte> span_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // The handshake of the client read and answered 101 with the accept of
    // its key and the subprotocol mqtt; false when it does not come
    bool answer_handshake(const net::connection& c) {
        char in[4096];
        size_t n = 0;
        while (n < sizeof in && std::string_view(in, n).find("\r\n\r\n") == std::string_view::npos) {
            auto r = c.read(room(reinterpret_cast<uint8_t*>(in) + n, sizeof in - n));
            if (!r || *r == 0) {
                return false;
            }
            n += *r;
        }
        const std::string_view head(in, n);
        const size_t k = head.find("Sec-WebSocket-Key: ");
        if (k == std::string_view::npos) {
            return false;
        }
        const size_t end = head.find("\r\n", k);
        const std::string_view key = head.substr(k + 19, end - k - 19);
        const sgcl::string accept = net::http::detail::ws_accept(key);
        const std::string answer = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "
                                 + std::string(accept.as_string_view()) + "\r\nSec-WebSocket-Protocol: mqtt\r\n\r\n";
        return bool(c.write(span_of(answer)));
    }

    // One client frame read whole (RFC 6455 §5.2) into `in` and unmasked:
    // its payload's size, 0 when it does not come or does not fit
    size_t read_frame(const net::connection& c, std::vector<uint8_t>& in) {
        uint8_t h[14];
        if (!c.read_full(room(h, 2))) {
            return 0;
        }
        uint64_t len = h[1] & 0x7F;
        size_t at = 2;
        if (len == 126 || len == 127) {
            const size_t k = len == 126 ? 2 : 8;
            if (!c.read_full(room(h + 2, k))) {
                return 0;
            }
            len = 0;
            for (size_t i = 0; i < k; ++i) {
                len = len << 8 | h[2 + i];
            }
            at += k;
        }
        if (!(h[1] & 0x80) || len > in.size() || !c.read_full(room(h + at, 4)) || !c.read_full(room(in.data(), size_t(len)))) {
            return 0;
        }
        for (size_t i = 0; i < len; ++i) {
            in[i] ^= h[at + i % 4];
        }
        return size_t(len);
    }

    bool holds(const std::vector<uint8_t>& in, size_t n, const std::string& text) {
        return std::string_view(reinterpret_cast<const char*>(in.data()), n).find(text) != std::string_view::npos;
    }

    std::vector<managed_scan::bytes_t> windows_of(const std::string& p) {
        std::vector<managed_scan::bytes_t> w;
        for (size_t at = 0; at + 32 <= p.size(); at += 32 * (p.size() / 512 + 1)) {
            w.emplace_back(p.begin() + std::ptrdiff_t(at), p.begin() + std::ptrdiff_t(at + 32));
        }
        return w;
    }

    FreedPatterns patterns_of(const std::string& p) {
        FreedPatterns f;
        const size_t step = 32 * (p.size() / 4096 + 1);
        for (size_t at = 0; at + 40 <= p.size(); at += step) {
            f.add(p.data() + at, 32);
            f.add_masked(p.data() + at, 40);   // 36 XORs: 40 bytes of the masked copy
        }
        return f;
    }
}

TEST(MqttWsSecretFreed, AConnectOverWebSocketLeavesNoPasswordBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    // the small frame (one buffer), the scratch written in parts, the room past 64 KiB
    for (const size_t size : {size_t(96), size_t(2000), size_t(65535)}) {
        const std::string password = password_of(size, size);
        std::vector<managed_scan::bytes_t> windows = windows_of(password);
        ASSERT_EQ(managed_scan::patterns_found(windows), 0u) << size << ": the password in managed memory before the CONNECT";
        const FreedPatterns patterns = patterns_of(password);
        ASSERT_FALSE(patterns.full());
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l);
        const sgcl::string url("ws://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/mqtt");
        std::vector<uint8_t> in(size + 1024);
        bool heard = false;
        bool connected = false;
        size_t blocks = 0;
        size_t seen = 0;
        std::string last;
        // The watch spans the scan's collections too: the connection's
        // state dies in the sweep that ends found_after, and with it the
        // scratch's plain block (the middle size's copy)
        FreedWatch w(patterns);
        const size_t managed = managed_scan::found_after(windows, [&] {
            {
                net::mqtt::client::options o;
                o.user = sgcl::string("alice");
                o.password = crypto::secret_text(std::string_view(password));
                o.timeout = std::chrono::seconds(30);
                auto connecting = async::spawn(net::mqtt::client::async_connect(url, o));
                auto served = l->accept();
                ASSERT_TRUE(served);
                served->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
                ASSERT_TRUE(answer_handshake(*served));
                const size_t n = read_frame(*served, in);
                heard = n && in[0] == 0x10 && holds(in, n, password);
                crypto::detail::secure_zero(in.data(), in.size());
                const uint8_t connack[] = {0x82, 0x05, 0x20, 0x03, 0x00, 0x00, 0x00};   // a binary frame: CONNACK v5, success, no properties
                ASSERT_TRUE(served->write(span<const byte>(reinterpret_cast<const byte*>(connack), sizeof connack)));
                auto c = connecting.wait();
                connected = c.has_value();
                if (c) {
                    (void)c->close();
                }
                (void)served->close();
            }
        });
        collector::clear_stack();
        collector::force_collect(true);
        w.stop();
        blocks = FreedWatch::blocks();
        seen = FreedWatch::seen();
        last = FreedWatch::last();
        (void)l->close();
        EXPECT_TRUE(heard) << size << ": the peer read another CONNECT";
        EXPECT_TRUE(connected) << size;
        EXPECT_GT(seen, 0u) << size;
        EXPECT_EQ(blocks, 0u) << size << ": a plain block freed with the password, plain or masked: " << last;
        EXPECT_EQ(managed, 0u) << size << ": the password in managed memory after the CONNECT";
    }
}
