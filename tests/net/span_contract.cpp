//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::connection's synchronous primitives on the caller's memory (DESIGN
// 833, 834): read, read_full and write take a span, so a stack array and a
// std::vector pass as they are, with no owner. At their boundaries: an empty
// span; a span larger than what the peer gives (read answers what came,
// read_full the end part way with the count); a write far past what the
// socket's buffers hold, to a reader that takes it slowly, over a bare
// socket and over TLS (DESIGN 301): every byte arrives, in order, from
// memory nobody owns.
#include <tests/types.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>
#include <tests/source_root.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <chrono>
#include <fstream>
#include <sstream>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace tls = sgcl::net::tls;

namespace {
    using namespace std::chrono_literals;

    net::connection wrap(int fd) {
        net::detail::prepare_socket(fd);
        return net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
    }

    // A socket pair whose buffers are small: a large write meets a full
    // buffer many times (DESIGN 301)
    void small_buffers(int fd) {
        int bytes = 4096;
        ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
    }

    // The pattern a write sends and a reader checks
    byte at(size_t i) noexcept {
        return byte(uint8_t(i * 131 + 7 + (i >> 12)));
    }

    std::vector<byte> pattern(size_t n) {
        std::vector<byte> v(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = at(i);
        }
        return v;
    }

    std::string str(const sgcl::string& s) {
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
}

// An empty span: read, read_full and write answer 0 at once, with nothing
// sent and nothing waited for (the peer has written nothing)
TEST(NetSpanContract_Tests, AnEmptySpan) {
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    auto a = wrap(p[0]);
    byte stack[1];
    auto r = a.read(span<byte>(stack).first(0));
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 0u);
    auto f = a.read_full(span<byte>());
    ASSERT_TRUE(f);
    EXPECT_EQ(*f, 0u);
    auto w = a.write(span<const byte>(stack).first(0));
    ASSERT_TRUE(w);
    EXPECT_EQ(*w, 0u);
    char probe;
    EXPECT_EQ(::recv(p[1], &probe, 1, MSG_DONTWAIT), -1);   // nothing on the wire
    (void)a.close();
    ::close(p[1]);
}

// A span larger than what the peer gives: read answers the 5 bytes that
// came into a stack array of 64; read_full of a std::vector of 64 answers
// the end part way, unexpected_eof with the 5 it read, those 5 in place;
// and after it, the end of the stream (0)
TEST(NetSpanContract_Tests, ASpanLargerThanThePeerGives) {
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    auto a = wrap(p[0]);
    ASSERT_EQ(::write(p[1], "hello", 5), 5);
    byte stack[64];
    auto r = a.read(span<byte>(stack));
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 5u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(stack), 5), "hello");
    ASSERT_EQ(::write(p[1], "world", 5), 5);
    ::close(p[1]);
    std::vector<byte> heap(64, byte(0xEE));
    auto f = a.read_full(span<byte>(heap));
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().code(), io::errc::unexpected_eof);
    EXPECT_EQ(f.error().count(), 5u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(heap.data()), 5), "world");
    EXPECT_EQ(heap[5], byte(0xEE));   // nothing past what came
    auto end = a.read(span<byte>(stack));
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, 0u);
    (void)a.close();
}

// One write of 1 MiB from a std::vector, through socket buffers of 4 KB, to
// a reader that takes 4 KB at a time with a pause between: the write meets
// a full buffer again and again (DESIGN 301) and answers the whole size;
// the reader sees every byte in order. Then a write from a stack array.
TEST(NetSpanContract_Tests, APartialWriteUnderASmallSocketBuffer) {
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    small_buffers(p[0]);
    small_buffers(p[1]);
    auto a = wrap(p[0]);
    a.set_deadline(sgcl::clock::now() + 60s);   // a net, not a measure
    constexpr size_t Total = size_t(1) << 20;
    constexpr size_t Tail = 3000;
    const auto data = pattern(Total);
    size_t got = 0;
    size_t wrong = Total + Tail;
    std::thread reader([fd = p[1], &got, &wrong] {   // a plain descriptor: no tracked word in the closure
        std::vector<char> chunk(4096);
        for (;;) {
            ssize_t n = ::read(fd, chunk.data(), chunk.size());
            if (n <= 0) {
                break;
            }
            for (ssize_t i = 0; i < n; ++i) {
                const size_t k = got + size_t(i);
                const byte want = k < Total ? at(k) : byte(uint8_t(k - Total));
                if (byte(chunk[size_t(i)]) != want && wrong == Total + Tail) {
                    wrong = k;
                }
            }
            got += size_t(n);
            std::this_thread::sleep_for(200us);
        }
    });
    auto w = a.write(span<const byte>(data));
    ASSERT_TRUE(w) << str(w.error().message());
    EXPECT_EQ(*w, Total);
    byte stack[Tail];
    for (size_t i = 0; i < Tail; ++i) {
        stack[i] = byte(uint8_t(i));
    }
    auto t = a.write(span<const byte>(stack));
    ASSERT_TRUE(t);
    EXPECT_EQ(*t, Tail);
    (void)a.close();
    reader.join();
    ::close(p[1]);
    EXPECT_EQ(got, Total + Tail);
    EXPECT_EQ(wrong, Total + Tail) << "first wrong byte";
}

// The same over TLS: a client's one write of 1 MiB from a std::vector, its
// records through socket buffers of 4 KB, read by the server through the
// synchronous read into a stack array of 1000 (smaller than a record: the
// rest of a record waits in the connection), slowly; then the server's
// read_full into a std::vector larger than the 7 bytes left, ended by the
// client's close part way
TEST(NetSpanContract_Tests, TlsReadsAndWritesTheCallersMemory) {
    int p[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
    small_buffers(p[0]);
    small_buffers(p[1]);
    auto c = wrap(p[0]);
    auto s = wrap(p[1]);
    c.set_deadline(sgcl::clock::now() + 60s);
    s.set_deadline(sgcl::clock::now() + 60s);
    tls::config scfg;
    scfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
    tls::config ccfg;
    ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
    ccfg.server_name = sgcl::string("localhost");
    constexpr size_t Total = size_t(1) << 20;
    // the server's results: plain data (pitfall 11)
    struct Seen {
        size_t got = 0;
        size_t wrong = Total;
        bool handshake = false;
        bool ended = false;
        size_t tail_count = 0;
        std::string tail;
    };
    Seen seen;
    Seen* out = &seen;
    std::thread server([&s, &scfg, out] {
        auto t = tls::server(s, scfg);
        if (!t) {
            return;
        }
        out->handshake = true;
        byte stack[1000];
        while (out->got < Total) {
            auto n = t->read(span<byte>(stack).first(std::min(sizeof(stack), Total - out->got)));
            if (!n || *n == 0) {
                break;
            }
            for (size_t i = 0; i < *n; ++i) {
                if (stack[i] != at(out->got + i) && out->wrong == Total) {
                    out->wrong = out->got + i;
                }
            }
            out->got += *n;
            if (out->got % 16384 < 1000) {
                std::this_thread::sleep_for(500us);
            }
        }
        std::vector<byte> rest(64);
        auto f = t->read_full(span<byte>(rest));
        if (!f && f.error().code() == io::errc::unexpected_eof) {
            out->ended = true;
            out->tail_count = f.error().count();
            out->tail.assign(reinterpret_cast<const char*>(rest.data()), out->tail_count);
        }
        (void)t->close();
    });
    auto t = tls::client(c, ccfg);
    ASSERT_TRUE(t) << str(t.error().message());
    const auto data = pattern(Total);
    auto w = t->write(span<const byte>(data));
    ASSERT_TRUE(w) << str(w.error().message());
    EXPECT_EQ(*w, Total);
    const char last[] = "the end";
    auto l = t->write(span<const byte>(reinterpret_cast<const byte*>(last), 7));
    ASSERT_TRUE(l);
    EXPECT_EQ(*l, 7u);
    (void)t->close();
    server.join();
    (void)c.close();
    (void)s.close();
    EXPECT_TRUE(out->handshake);
    EXPECT_EQ(out->got, Total);
    EXPECT_EQ(out->wrong, Total) << "first wrong byte";
    EXPECT_TRUE(out->ended);
    EXPECT_EQ(out->tail_count, 7u);
    EXPECT_EQ(out->tail, "the end");
}
