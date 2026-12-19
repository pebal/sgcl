//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A gRPC call with the channel's credentials (RULES 3.17, DESIGN 1017 (b),
// 1033): the hook's secret_text goes into the http request's Authorization
// secret, never a field; the HEADERS block that carries it is encoded with
// no growth, sent in place and zeroed once written, and the request's copy
// is zeroed once the call's head is answered. The freed-block watch
// (tests/net/ssh/freed_watch.h) looks for the token and the HPACK Huffman
// code of "Bearer <token>"; the managed pages are scanned after. The peer
// is an HTTP/2 server by hand on this thread (h2c by prior knowledge, as
// the channel's http:// target goes): it reads the call's HEADERS into a
// buffer zeroed after and answers :status 200 with END_STREAM, which the
// call reports as an error (no grpc-status): what is watched is the send.
// On 2a30b3ac8 the value lived in the request's field and in the HPACK
// scratch and output, freed unzeroed.
#include <sgcl/async/async.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/socket.h>
#include <src/net/http/detail/h2/hpack.h>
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
    namespace grpc = sgcl::net::grpc;

    struct hello {
        string name;

        void describe(field_list& f) {
            f.add("name", name).number(1);
        }
    };

    std::string secret_of(size_t n, size_t seed) {
        std::string p;
        p.reserve(n + 4);   // once: no growth leaves a piece of it in a freed block a later allocation reuses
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

    bool holds(const uint8_t* in, size_t n, std::string_view text) {
        return std::string_view(reinterpret_cast<const char*>(in), n).find(text) != std::string_view::npos;
    }

    // As tests/net/http/secrets_freed.cpp's h2_answer: the client's frames
    // read to the end of stream 1's HEADERS, our SETTINGS and the ACK of
    // its, then HEADERS :status 200 with END_STREAM
    bool h2_answer(const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
        const uint8_t settings[] = {0, 0, 0, 4, 0, 0, 0, 0, 0};
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(settings), sizeof settings))) {
            return false;
        }
        size_t at = 24;
        bool acked = false;
        for (;;) {
            while (n < at + 9 || n < at + 9 + (size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2])) {
                if (n == cap) {
                    return false;
                }
                auto r = c.read(room(in + n, cap - n));
                if (!r || *r == 0) {
                    return false;
                }
                n += *r;
            }
            const size_t len = size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2];
            const uint8_t type = in[at + 3];
            const uint8_t flags = in[at + 4];
            if (type == 4 && !(flags & 1) && !acked) {
                const uint8_t ack[] = {0, 0, 0, 4, 1, 0, 0, 0, 0};
                (void)c.write(span<const byte>(reinterpret_cast<const byte*>(ack), sizeof ack));
                acked = true;
            }
            at += 9 + len;
            if ((type == 1 || type == 9) && (flags & 4)) {
                break;
            }
        }
        const uint8_t ok[] = {0, 0, 1, 1, 5, 0, 0, 0, 1, 0x88};
        return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(ok), sizeof ok)));
    }

    async::task<bool> call_once(grpc::channel ch) {
        auto r = co_await ch.async_call<hello, hello>("/demo.Who/Ami", hello{string("x")});
        co_return !r.has_value();   // no grpc-status: an error, after the request went
    }
}

TEST(GrpcSecretsFreed, ACallsCredentialsLeaveNothingBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const std::string token = secret_of(96, 9);
    const std::string bearer = "Bearer " + token;
    std::string huffman;
    net::http::detail::h2::huffman_encode(huffman, bearer);   // the table of the library's, held to RFC 7541 Appendix B by tests/net/http/hpack.cpp
    FreedPatterns p;
    p.add_windows(token.data(), token.size(), 32, 16);
    p.add_windows(huffman.data(), huffman.size(), 32, 16);
    ASSERT_FALSE(p.full());
    std::vector<managed_scan::bytes_t> managed;
    for (const std::string* s : {&token, static_cast<const std::string*>(&huffman)}) {
        for (size_t at = 0; at + 32 <= s->size(); at += 16) {
            managed.emplace_back(s->begin() + std::ptrdiff_t(at), s->begin() + std::ptrdiff_t(at + 32));
        }
    }
    ASSERT_EQ(managed_scan::patterns_found(managed), 0u) << "the token in managed memory before the call";
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    grpc::channel::options o;
    o.credentials_over_plaintext = true;
    o.timeout = std::chrono::seconds(30);
    o.credentials = [&bearer]() -> async::task<expected<crypto::secret_text, grpc::error>> {
        co_return crypto::secret_text(std::string_view(bearer));
    };
    const string base("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()));
    bool heard = false;
    bool ended = false;
    size_t blocks = 0;
    size_t seen = 0;
    std::string last;
    std::vector<uint8_t> in(1 << 16);
    const size_t found = managed_scan::found_after(managed, [&] {
        FreedWatch w(p);
        {
            grpc::channel ch(base, o);
            auto called = async::spawn(call_once(ch));
            auto c = l->accept();
            if (c) {
                c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
                size_t n = 0;
                heard = h2_answer(*c, in.data(), in.size(), n) && (holds(in.data(), n, token) || holds(in.data(), n, huffman));
                crypto::detail::secure_zero(in.data(), in.size());
            }
            ended = called.wait();
            ch.close();
            if (c) {
                (void)c->close();
            }
        }
        w.stop();
        blocks = FreedWatch::blocks();
        seen = FreedWatch::seen();
        last = FreedWatch::last();
    });
    (void)l->close();
    EXPECT_TRUE(heard) << "the peer did not read the authorization";
    EXPECT_TRUE(ended);
    EXPECT_GT(seen, 0u);
    EXPECT_EQ(blocks, 0u) << "a plain block freed with the token in a form: " << last;
    EXPECT_EQ(found, 0u) << "the token in managed memory after the call";
}
