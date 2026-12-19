//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::http's synchronous primitives on the caller's memory (DESIGN 833,
// 834): response_writer::write takes a span (a std::vector and a stack array
// as they are), and a response's body read through its io::reader reads
// into a span (the body over the wire, Body; and a body stored by the cache
// as it is read, CacheTee). At their boundaries: an empty span; a span
// larger than the body; a writer's 1 MiB through a socket buffer of 4 KB to
// a reader that takes it slowly (DESIGN 301).
#include <tests/types.h>
#include <sgcl/net/http/http.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <sgcl/io/detail/tables.h>

#include <array>
#include <atomic>
#include <chrono>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace http = sgcl::net::http;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    byte at(size_t i) noexcept {
        return byte(uint8_t(i * 131 + 7 + (i >> 12)));
    }

    constexpr size_t Total = size_t(1) << 20;
    constexpr size_t Tail = 3000;

    // A server whose handler writes 1 MiB from a std::vector and 3000 from a
    // stack array, by write(span); and a small body for the cache
    struct Origin {
        http::server srv;
        std::atomic<int> small{0};

        Origin() {
            srv.route("GET /big", [](http::request, http::response_writer w) {
                std::vector<byte> data(Total);
                for (size_t i = 0; i < Total; ++i) {
                    data[i] = at(i);
                }
                w.set_header("Content-Length", sgcl::string(std::to_string(Total + Tail)));
                (void)w.write(span<const byte>(data));   // a failed write shows as a short body
                byte stack[Tail];
                for (size_t i = 0; i < Tail; ++i) {
                    stack[i] = byte(uint8_t(i));
                }
                (void)w.write(span<const byte>(stack));
            });
            srv.route("GET /empty", [](http::request, http::response_writer w) {
                byte none[1];
                auto e = w.write(span<const byte>(none).first(0));
                w.write(sgcl::string(e && *e == 0 ? "zero" : "wrong"));
            });
            srv.route("GET /small", [this](http::request, http::response_writer w) {
                w.set_header("Cache-Control", "max-age=60");
                w.write(sgcl::string("small-" + std::to_string(++small)));
            });
        }
    };

    std::string host_port(const http::test_server& ts) {
        std::string u = text(ts.url());
        return u.substr(u.find("//") + 2);
    }

    // The body of a response read through its io::reader into a stack array
    // of 7, 7 at most a read
    std::string read_in_sevens(const http::response& r) {
        io::reader body = r.body();
        byte stack[7];
        std::string got;
        for (;;) {
            auto n = body.read(span<byte>(stack));
            if (!n || *n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(stack), *n);
        }
        return got;
    }
}

// response_writer::write of 1 MiB from a std::vector and 3000 from a stack
// array, through a client's socket buffer of 4 KB read slowly: the response
// meets a full buffer again and again (DESIGN 301), and every byte arrives
// in order. An empty span writes 0 and nothing.
TEST(HttpSpanContract_Tests, TheWritersSpanUnderAPartialWrite) {
    Origin o;
    http::test_server ts(o.srv);
    auto tcp = net::tcp::connect(sgcl::string(host_port(ts)));
    ASSERT_TRUE(tcp);
    const int fd = static_cast<net::detail::SocketConn&>(net::detail::ConnectionAccess::impl(*tcp)).fd();
    const int bytes = 4096;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
    net::connection c = *tcp;
    c.set_read_deadline(sgcl::clock::now() + 60s);   // a net, not a measure
    ASSERT_TRUE(c.write(sgcl::string("GET /big HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")));
    std::string got;
    std::array<std::byte, 4096> piece;
    size_t since = 0;
    for (;;) {
        auto n = c.read(span<byte>(piece));
        if (!n || *n == 0) {
            break;
        }
        got.append(reinterpret_cast<const char*>(piece.data()), *n);
        since += *n;
        if (since >= (16 << 10)) {
            since = 0;
            std::this_thread::sleep_for(1ms);
        }
    }
    (void)c.close();
    const size_t head = got.find("\r\n\r\n");
    ASSERT_NE(head, std::string::npos);
    EXPECT_EQ(got.substr(0, 15), "HTTP/1.1 200 OK");
    const std::string body = got.substr(head + 4);
    ASSERT_EQ(body.size(), Total + Tail);
    size_t wrong = body.size();
    for (size_t k = 0; k < body.size() && wrong == body.size(); ++k) {
        const byte want = k < Total ? at(k) : byte(uint8_t(k - Total));
        if (byte(body[k]) != want) {
            wrong = k;
        }
    }
    EXPECT_EQ(wrong, body.size()) << "first wrong byte";
    auto empty = ts.client().get(ts.url() + "/empty");
    ASSERT_TRUE(empty);
    EXPECT_EQ(text(*empty->text()), "zero");
    ts.close();
}

// A response's body read synchronously into the caller's memory: an empty
// span answers 0 and takes nothing; a stack array of 7 reads the body in
// pieces of at most 7; a std::vector larger than what is left takes the
// rest, then the end (0)
TEST(HttpSpanContract_Tests, TheBodyReadsIntoTheCallersMemory) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c = ts.client();
    auto r = c.get(ts.url() + "/big");
    ASSERT_TRUE(r);
    io::reader body = r->body();
    byte none[1];
    auto e = body.read(span<byte>(none).first(0));
    ASSERT_TRUE(e);
    EXPECT_EQ(*e, 0u);
    byte stack[7];
    auto n = body.read(span<byte>(stack));
    ASSERT_TRUE(n);
    ASSERT_GT(*n, 0u);
    ASSERT_LE(*n, 7u);
    size_t got = *n;
    size_t wrong = Total + Tail;
    for (size_t i = 0; i < *n; ++i) {
        if (stack[i] != at(i)) {
            wrong = i;
        }
    }
    std::vector<byte> heap(Total + Tail + 100, byte(0xEE));
    for (;;) {
        auto m = body.read(span<byte>(heap));
        ASSERT_TRUE(m) << text(m.error().message());
        if (*m == 0) {
            break;
        }
        for (size_t i = 0; i < *m && wrong == Total + Tail; ++i) {
            const size_t k = got + i;
            const byte want = k < Total ? at(k) : byte(uint8_t(k - Total));
            if (heap[i] != want) {
                wrong = k;
            }
        }
        got += *m;
    }
    EXPECT_EQ(got, Total + Tail);
    EXPECT_EQ(wrong, Total + Tail) << "first wrong byte";
    auto again = body.read(span<byte>(heap));
    ASSERT_TRUE(again);
    EXPECT_EQ(*again, 0u);
    ts.close();
}

// A body the cache stores as it is read (CacheTee), read synchronously into
// a stack array of 7: an empty span takes nothing and stores nothing yet;
// the body read whole is stored at its end, and the next request is a hit
// with the same bytes. The tee reads its source synchronously, so io's
// bounce is not asked for (reads_through_async false). Before, the 0 of the
// empty read was taken as the body's end: the entry was stored with no
// bytes at once, and the next request was a hit with an empty body (fails
// on cb6e0d9e0: size 1 before the read, bytes 0, the hit's body "")
TEST(HttpSpanContract_Tests, TheCachesTeeReadsIntoTheCallersMemory) {
    Origin o;
    http::test_server ts(o.srv);
    http::client c = ts.client();
    c.cache = http::cache();
    auto first = c.get(ts.url() + "/small");
    ASSERT_TRUE(first);
    EXPECT_EQ(first->from_cache(), http::response::cache_status::miss);
    io::reader body = first->body();
    EXPECT_FALSE(io::detail::reads_through_async(body, 7));
    byte none[1];
    auto e = body.read(span<byte>(none).first(0));
    ASSERT_TRUE(e);
    EXPECT_EQ(*e, 0u);
    EXPECT_EQ(c.cache->size(), 0u);   // nothing stored before the end
    EXPECT_EQ(read_in_sevens(*first), "small-1");
    EXPECT_EQ(c.cache->size(), 1u);   // stored at the end
    EXPECT_EQ(c.cache->bytes(), 7u);
    auto second = c.get(ts.url() + "/small");
    ASSERT_TRUE(second);
    EXPECT_EQ(second->from_cache(), http::response::cache_status::hit);
    EXPECT_EQ(read_in_sevens(*second), "small-1");
    EXPECT_EQ(o.small.load(), 1);
    ts.close();
}
